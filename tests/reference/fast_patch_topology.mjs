// Verbatim frozen JS reference oracle extracted from index.html (commit 471e04f)
// before wiring PWA FastPatch topology planning to shared C++23 WASM.
// Used solely by tests to verify bit-exact parity of the C++23 module.

export function createFastPatchTopologyOracle({ K, wasmCore = null, fastPatchJobs = () => null } = {}) {
  const FrameSpline = { K: () => K };
  const FrameWasmCore = wasmCore;

  const fastPatchF32=new Float32Array(1),fastPatchU32=new Uint32Array(fastPatchF32.buffer);
  const fastPatchF2U=x=>{fastPatchF32[0]=x;return fastPatchU32[0];};
  const FAST_PENT_VX=[0.0,0.9510565162951535,0.5877852522924731,-0.5877852522924731,-0.9510565162951535];
  const FAST_PENT_VY=[-1.0,-0.30901699437494745,0.8090169943749473,0.8090169943749475,-0.30901699437494734];
  const FAST_RMF_N=16;

  function fastPatchIsCanonical(p0,p3){
    if(p0[0]!==p3[0])return p0[0]<p3[0];
    if(p0[1]!==p3[1])return p0[1]<p3[1];
    return p0[2]<=p3[2];
  }
  function fastPatchEdgeIsStraight(p0,p3,ha,hb){
    const dx=p3[0]-p0[0],dy=p3[1]-p0[1],dz=p3[2]-p0[2],ch2=dx*dx+dy*dy+dz*dz,ch=Math.sqrt(ch2);
    if(ch<=1e-12)return true;
    const haL=Math.hypot(ha[0],ha[1],ha[2]),hbL=Math.hypot(hb[0],hb[1],hb[2]);
    if(haL<=1e-6*ch&&hbL<=1e-6*ch)return true;
    const aP=(ha[0]*dx+ha[1]*dy+ha[2]*dz)/ch2,bP=(hb[0]*dx+hb[1]*dy+hb[2]*dz)/ch2;
    if(aP<-1e-5||aP>1+1e-5||bP>1e-5||bP<-1-1e-5)return false;
    const aPerp=Math.hypot(ha[0]-aP*dx,ha[1]-aP*dy,ha[2]-aP*dz);
    const bPerp=Math.hypot(hb[0]-bP*dx,hb[1]-bP*dy,hb[2]-bP*dz);
    return aPerp<=1e-5*ch&&bPerp<=1e-5*ch;
  }
  function fastPatchBezEval(p0,p1,p2,p3,t){
    if(t<=0)return [p0[0],p0[1],p0[2]];
    if(t>=1)return [p3[0],p3[1],p3[2]];
    const s=1-t,s2=s*s,t2=t*t,b1=3*s2*t,b2=3*s*t2,b3=t2*t;
    return [p0[0]+(p1[0]-p0[0])*b1+(p2[0]-p0[0])*b2+(p3[0]-p0[0])*b3,p0[1]+(p1[1]-p0[1])*b1+(p2[1]-p0[1])*b2+(p3[1]-p0[1])*b3,p0[2]+(p1[2]-p0[2])*b1+(p2[2]-p0[2])*b2+(p3[2]-p0[2])*b3];
  }
  function fastPatchBezDeriv(p0,p1,p2,p3,t){
    const s=1-t,w0=3*s*s,w1=6*s*t,w2=3*t*t;
    return [(p1[0]-p0[0])*w0+(p2[0]-p1[0])*w1+(p3[0]-p2[0])*w2,(p1[1]-p0[1])*w0+(p2[1]-p1[1])*w1+(p3[1]-p2[1])*w2,(p1[2]-p0[2])*w0+(p2[2]-p1[2])*w1+(p3[2]-p2[2])*w2];
  }
  function fastPatchBezTangent(p0,p1,p2,p3,t){
    const ch=Math.max(1e-12,Math.hypot(p3[0]-p0[0],p3[1]-p0[1],p3[2]-p0[2]));
    const d=fastPatchBezDeriv(p0,p1,p2,p3,t),dl=Math.hypot(d[0],d[1],d[2]);
    if(dl>1e-6*ch)return [d[0]/dl,d[1]/dl,d[2]/dl];
    const alt=t<=0.5?[p2[0]-p0[0],p2[1]-p0[1],p2[2]-p0[2]]:[p3[0]-p1[0],p3[1]-p1[1],p3[2]-p1[2]];
    const al=Math.hypot(alt[0],alt[1],alt[2]);
    if(al>1e-6*ch)return [alt[0]/al,alt[1]/al,alt[2]/al];
    const c=[p3[0]-p0[0],p3[1]-p0[1],p3[2]-p0[2]],cl=Math.hypot(c[0],c[1],c[2])||1;
    return [c[0]/cl,c[1]/cl,c[2]/cl];
  }
  const FAST_PATCH_MAX_SUBDIV=256;
  const FAST_PATCH_MAX_QUADS=2000000;
  function fastPatchOrganicEffectiveSubdiv(subdiv,cellCount,lodScale=1){
    const req=Math.max(1,Math.min(FAST_PATCH_MAX_SUBDIV,Math.round((subdiv||6)*lodScale)));
    const cap=Math.max(1,Math.floor(Math.sqrt(FAST_PATCH_MAX_QUADS/Math.max(1,cellCount))));
    return Math.min(req,cap);
  }
  function cadEdgeKnots(data,id,count=0){
    const breaks=FrameSpline.K().splineBreaks(data,id);
    if(!count||count===breaks.length-1)return breaks;
    const result=[breaks[0]],last=breaks.length-1;
    for(let k=1;k<count;k++){
      const at=k*last/count,j=Math.floor(at);
      result.push({t:breaks[j].t+(breaks[j+1].t-breaks[j].t)*(at-j)});
    }
    result.push(breaks[last]);
    return result;
  }
  function fastPatchEdgeSubdiv(data,edge){
    return cadEdgeKnots(data,edge.id).length-1;
  }
  function cadEdgeSamples(data,id,count=0){
    const K=FrameSpline.K(),cp=K.segmentPoints(data,id);
    return cadEdgeKnots(data,id,count).map(({t})=>({
      t,bezierT:t,position:K.cubicPoint(cp,t),exactTangent:K.cubicDerivative(cp,t)
    }));
  }
  function organicEdgeSamples(p0,p3,ha,hb,n){
    const ch=Math.hypot(p3[0]-p0[0],p3[1]-p0[1],p3[2]-p0[2]);
    const straight=ch>1e-12&&Math.hypot(ha[0],ha[1],ha[2])<=1e-6*ch&&Math.hypot(hb[0],hb[1],hb[2])<=1e-6*ch;
    const p1=straight?[p0[0]+(p3[0]-p0[0])/3,p0[1]+(p3[1]-p0[1])/3,p0[2]+(p3[2]-p0[2])/3]:[p0[0]+ha[0],p0[1]+ha[1],p0[2]+ha[2]];
    const p2=straight?[p0[0]+2*(p3[0]-p0[0])/3,p0[1]+2*(p3[1]-p0[1])/3,p0[2]+2*(p3[2]-p0[2])/3]:[p3[0]+hb[0],p3[1]+hb[1],p3[2]+hb[2]];
    const out=[];
    if(straight||n<=1){
      for(let i=0;i<=n;i++){
        const s=i/n;
        out.push({t:s,bezierT:s,position:fastPatchBezEval(p0,p1,p2,p3,s),exactTangent:fastPatchBezDeriv(p0,p1,p2,p3,s)});
      }
      return out;
    }
    const cum=new Float64Array(FAST_RMF_N+1);
    FrameWasmCore.organicEdgeDensityOne(p3[0]-p0[0],p3[1]-p0[1],p3[2]-p0[2],ha[0],ha[1],ha[2],hb[0],hb[1],hb[2],cum,1);
    for(let i=0;i<=n;i++){
      const s=i/n;let tBez;
      if(i===0)tBez=0;else if(i===n)tBez=1;
      else{
        let lo=0,hi=FAST_RMF_N;
        for(let step=0;step<4;step++){const mid=(lo+hi)>>1;if(cum[mid]<=s)lo=mid;else hi=mid;}
        const k0=cum[lo],k1=cum[hi],frac=k1>k0+1e-12?(s-k0)/(k1-k0):0;
        tBez=(lo+frac)/FAST_RMF_N;
      }
      out.push({t:s,bezierT:tBez,position:fastPatchBezEval(p0,p1,p2,p3,tBez),exactTangent:fastPatchBezDeriv(p0,p1,p2,p3,tBez)});
    }
    return out;
  }
  function fastPatchCellIsPlanar(data,fill){
    const pts=[];
    for(const loop of fill.loops)for(const r of loop){
      const e=data.segments[r.edge];if(!e)continue;
      const a=data.vertices[e.a],b=data.vertices[e.b],ha=e.ha||[0,0,0],hb=e.hb||[0,0,0];
      pts.push(a,[a[0]+ha[0],a[1]+ha[1],a[2]+ha[2]],[b[0]+hb[0],b[1]+hb[1],b[2]+hb[2]],b);
    }
    if(pts.length<3)return true;
    const o=pts[0];let bestD2=0,far=pts[1];
    for(let i=1;i<pts.length;i++){const d2=(pts[i][0]-o[0])**2+(pts[i][1]-o[1])**2+(pts[i][2]-o[2])**2;if(d2>bestD2){bestD2=d2;far=pts[i];}}
    const scale=Math.sqrt(bestD2);if(scale<=1e-12)return true;
    const u=[far[0]-o[0],far[1]-o[1],far[2]-o[2]];
    let nx=0,ny=0,nz=0,bestN2=0;
    for(let i=1;i<pts.length;i++){
      const vx=pts[i][0]-o[0],vy=pts[i][1]-o[1],vz=pts[i][2]-o[2];
      const cx=u[1]*vz-u[2]*vy,cy=u[2]*vx-u[0]*vz,cz=u[0]*vy-u[1]*vx,n2=cx*cx+cy*cy+cz*cz;
      if(n2>bestN2){bestN2=n2;nx=cx;ny=cy;nz=cz;}
    }
    if(bestN2<=1e-24)return true;
    const invN=1/Math.sqrt(bestN2);nx*=invN;ny*=invN;nz*=invN;
    const tol=Math.max(1e-5,scale*1e-4);
    for(let i=1;i<pts.length;i++){
      const d=Math.abs((pts[i][0]-o[0])*nx+(pts[i][1]-o[1])*ny+(pts[i][2]-o[2])*nz);
      if(d>tol)return false;
    }
    return true;
  }
  function fastPatchCollapseCollinearSides(data,loop){
    const orientedCP=r=>{
      const e=data.segments[r.edge],pa=data.vertices[e.a],pb=data.vertices[e.b],ha=e.ha||[0,0,0],hb=e.hb||[0,0,0];
      const p1=[pa[0]+ha[0],pa[1]+ha[1],pa[2]+ha[2]],p2=[pb[0]+hb[0],pb[1]+hb[1],pb[2]+hb[2]];
      return r.reversed?[pb,p2,p1,pa]:[pa,p1,p2,pb];
    };
    const groups=loop.map(r=>{const e=data.segments[r.edge];return {refs:[r],cp:orientedCP(r),startVert:r.reversed?e.b:e.a,endVert:r.reversed?e.a:e.b};});
    const collinear=(gA,gB)=>{
      const p0=gA.cp[0],p3=gB.cp[3],sx=p3[0]-p0[0],sy=p3[1]-p0[1],sz=p3[2]-p0[2],s2=sx*sx+sy*sy+sz*sz;
      if(s2<=1e-18)return false;
      const dA=[gA.cp[3][0]-p0[0],gA.cp[3][1]-p0[1],gA.cp[3][2]-p0[2]];
      const dB=[p3[0]-gB.cp[0][0],p3[1]-gB.cp[0][1],p3[2]-gB.cp[0][2]];
      if(dA[0]*dB[0]+dA[1]*dB[1]+dA[2]*dB[2]<=0)return false;
      const lim=1e-9*s2*s2;
      for(const pt of [...gA.cp,...gB.cp]){
        const dx=pt[0]-p0[0],dy=pt[1]-p0[1],dz=pt[2]-p0[2];
        const cx=dy*sz-dz*sy,cy=dz*sx-dx*sz,cz=dx*sy-dy*sx;
        if(cx*cx+cy*cy+cz*cz>lim)return false;
      }
      return true;
    };
    let changed=true;
    while(changed&&groups.length>2){
      changed=false;
      for(let i=0;i<groups.length;i++){
        const j=(i+1)%groups.length,gA=groups[i],gB=groups[j];
        if(!collinear(gA,gB))continue;
        const p0=gA.cp[0],p3=gB.cp[3],dx=p3[0]-p0[0],dy=p3[1]-p0[1],dz=p3[2]-p0[2];
        const merged={refs:[...gA.refs,...gB.refs],cp:[p0,[p0[0]+dx/3,p0[1]+dy/3,p0[2]+dz/3],[p0[0]+2*dx/3,p0[1]+2*dy/3,p0[2]+2*dz/3],p3],startVert:gA.startVert,endVert:gB.endVert};
        if(j===0){groups.pop();groups[0]=merged;}else groups.splice(i,2,merged);
        changed=true;break;
      }
    }
    return groups;
  }
  function fastPatchUseFlatCap(data,fill,subdiv,patchUV,edgeSubdivs=null,edgeMap=null){
    const loop=fill.loops[0],sides=loop.length;
    if(fill.loops.length>1)return true;
    if(fill.grid&&!fill.planar)return false;
    if(!fastPatchCellIsPlanar(data,fill))return false;
    if(sides>5)return true;
    if(subdiv>0||patchUV)return false;
    if(sides===5||sides===2)return true;
    if(sides===3&&edgeSubdivs&&edgeMap&&loop.filter(r=>edgeSubdivs[edgeMap.get(r.edge)]>1).length>=2)return true;
    if(sides===4&&edgeSubdivs&&edgeMap){
      const n0=edgeSubdivs[edgeMap.get(loop[0].edge)]||1,n1=edgeSubdivs[edgeMap.get(loop[1].edge)]||1;
      const n2=edgeSubdivs[edgeMap.get(loop[2].edge)]||1,n3=edgeSubdivs[edgeMap.get(loop[3].edge)]||1;
      if((Math.max(n0,n2)>1&&Math.max(n1,n3)>1)||
          Math.max(n0,n2)>2*Math.min(n0,n2)||Math.max(n1,n3)>2*Math.min(n1,n3))return true;
    }
    const pts=[],tIn=[],tOut=[],corners=[];
    for(let k=0;k<sides;k++){
      const r=loop[k],e=data.segments[r.edge];
      const pa=data.vertices[e.a],pb=data.vertices[e.b],ha=e.ha||[0,0,0],hb=e.hb||[0,0,0];
      const p0=r.reversed?pb:pa,p3=r.reversed?pa:pb;
      const h0=r.reversed?hb:ha,h1=r.reversed?ha:hb;
      const p1=[p0[0]+h0[0],p0[1]+h0[1],p0[2]+h0[2]],p2=[p3[0]+h1[0],p3[1]+h1[1],p3[2]+h1[2]];
      corners.push(p0);pts.push(p0,fastPatchBezEval(p0,p1,p2,p3,0.5));
      tOut.push(fastPatchBezTangent(p0,p1,p2,p3,0));
      tIn.push(fastPatchBezTangent(p0,p1,p2,p3,1));
    }
    let nx=0,ny=0,nz=0;
    for(let i=0;i<pts.length;i++){
      const a=pts[i],b=pts[(i+1)%pts.length];
      nx+=(a[1]-b[1])*(a[2]+b[2]);ny+=(a[2]-b[2])*(a[0]+b[0]);nz+=(a[0]-b[0])*(a[1]+b[1]);
    }
    const nL=Math.hypot(nx,ny,nz);if(nL<=1e-12)return true;
    nx/=nL;ny/=nL;nz/=nL;
    for(let k=0;k<sides;k++){
      const tp=tIn[(k+sides-1)%sides],tn=tOut[k];
      if(tp[0]*tn[0]+tp[1]*tn[1]+tp[2]*tn[2]>0.92)return true;
      const cx=tp[1]*tn[2]-tp[2]*tn[1],cy=tp[2]*tn[0]-tp[0]*tn[2],cz=tp[0]*tn[1]-tp[1]*tn[0];
      if(cx*nx+cy*ny+cz*nz<-1e-3)return true;
      if(sides>=3){
        const pm=corners[(k+sides-1)%sides],pc=corners[k],pp=corners[(k+1)%sides];
        const u=[pc[0]-pm[0],pc[1]-pm[1],pc[2]-pm[2]],v=[pp[0]-pc[0],pp[1]-pc[1],pp[2]-pc[2]];
        const ul=Math.hypot(u[0],u[1],u[2])||1,vl=Math.hypot(v[0],v[1],v[2])||1;
        const qx=(u[1]*v[2]-u[2]*v[1])/(ul*vl),qy=(u[2]*v[0]-u[0]*v[2])/(ul*vl),qz=(u[0]*v[1]-u[1]*v[0])/(ul*vl);
        if(qx*nx+qy*ny+qz*nz<-1e-3)return true;
      }
    }
    return false;
  }
  function fastPatchQuadTwistMin(data,loop,subdiv){
    if(subdiv>0)return 1;
    const P=loop.map(r=>{const e=data.segments[r.edge];return data.vertices[r.reversed?e.b:e.a];});
    const norms=[];
    for(let k=0;k<4;k++){
      const c=P[k],a=P[(k+1)%4],b=P[(k+3)%4];
      const ux=a[0]-c[0],uy=a[1]-c[1],uz=a[2]-c[2],vx=b[0]-c[0],vy=b[1]-c[1],vz=b[2]-c[2];
      const nx=uy*vz-uz*vy,ny=uz*vx-ux*vz,nz=ux*vy-uy*vx,l=Math.hypot(nx,ny,nz);
      if(l>1e-12)norms.push([nx/l,ny/l,nz/l]);
    }
    let maxAng=0;
    for(let i=0;i<norms.length;i++)for(let j=i+1;j<norms.length;j++){
      const dp=Math.max(-1,Math.min(1,norms[i][0]*norms[j][0]+norms[i][1]*norms[j][1]+norms[i][2]*norms[j][2]));
      const ang=Math.acos(dp)*(180/Math.PI);if(ang>maxAng)maxAng=ang;
    }
    if(maxAng<=1.0)return 1;
    const angDeg=Math.max(1,Math.min(90,+(data.approximation?.angle??10)||10));
    return Math.max(2,Math.min(16,Math.ceil(maxAng/angDeg)));
  }
  function fastPatchSubdivKey(data,fills,modeOrSubdiv,subdivOrUV=null,patchUVArg=null,prior=null,changes=null){
    const mode=typeof modeOrSubdiv==='string'?modeOrSubdiv:(modeOrSubdiv>0?'organic':'cad');
    const subdiv=typeof modeOrSubdiv==='string'?Math.max(0,Math.min(FAST_PATCH_MAX_SUBDIV,Math.round(subdivOrUV||0))):Math.max(0,Math.min(FAST_PATCH_MAX_SUBDIV,Math.round(modeOrSubdiv||0)));
    const patchUV=typeof modeOrSubdiv==='string'?patchUVArg:subdivOrUV;
    if(mode==='organic')return 'O:'+subdiv;
    const lod=prior?.lods.get(prior.fullLod),jobs=changes&&fastPatchJobs(prior,lod,changes);
    if(jobs){
      const parts=lod.edgeSubdivs.slice(),cellParts=prior.subdivKey.split('|')[1].split(',');
      for(const i of jobs.edges)parts[i]=fastPatchEdgeSubdiv(data,data.segments[prior.cageEdgeIds[i]]);
      for(const i of jobs.cells){
        const fill=fills[i];
        cellParts[i]=fastPatchUseFlatCap(data,fill,0,patchUV,parts,prior.edgeMap)?'C':
          fill.loops[0].length===4?fastPatchQuadTwistMin(data,fill.loops[0],0):'0';
      }
      return 'A:'+parts.join(',')+'|'+cellParts.join(',');
    }
    const ids=Object.keys(data.segments),edgeMap=new Map(ids.map((id,i)=>[id,i])),parts=new Uint32Array(ids.length);
    for(let i=0;i<ids.length;i++)parts[i]=fastPatchEdgeSubdiv(data,data.segments[ids[i]],0,1);
    const cellParts=fills?new Array(fills.length):[];
    if(fills)for(let i=0;i<fills.length;i++){
      const fill=fills[i];
      if(fastPatchUseFlatCap(data,fill,0,patchUV,parts,edgeMap))cellParts[i]='C';
      else if(fill.loops.length===1&&fill.loops[0].length===4)cellParts[i]=fastPatchQuadTwistMin(data,fill.loops[0],0);
      else cellParts[i]='0';
    }
    return 'A:'+Array.from(parts).join(',')+'|'+cellParts.join(',');
  }
  function fastPatchClosedOrient(data,fills){
    const K=FrameSpline.K(),inc=new Map(),flips=new Uint8Array(fills.length),visited=new Uint8Array(fills.length);
    for(let ci=0;ci<fills.length;ci++)for(const loop of fills[ci].loops)for(const r of loop){
      let list=inc.get(r.edge);if(!list)inc.set(r.edge,list=[]);list.push([ci,r.reversed?1:0]);
    }
    const adj=Array.from({length:fills.length},()=>[]);
    for(const list of inc.values()){
      if(list.length===2){
        const [a,ra]=list[0],[b,rb]=list[1];
        if(a!==b){const sameDir=ra===rb?1:0;adj[a].push([b,sameDir]);adj[b].push([a,sameDir]);}
      }
    }
    const comps=[];
    for(let seed=0;seed<fills.length;seed++){
      if(visited[seed])continue;
      const queue=[seed];visited[seed]=1;
      for(let h=0;h<queue.length;h++){
        const cur=queue[h];
        for(const [nb,xor]of adj[cur])if(!visited[nb]){visited[nb]=1;flips[nb]=flips[cur]^xor;queue.push(nb);}
      }
      let isClosed=true;
      for(const ci of queue)for(const loop of fills[ci].loops)for(const r of loop)if(inc.get(r.edge).length!==2){isClosed=false;break;}
      comps.push({cells:queue,closed:isClosed});
    }
    const allClosed=comps.length>0&&comps.every(c=>c.closed);
    const origin=Object.values(data.vertices)[0]||[0,0,0];
    const loopAreaVec=(loop,ref)=>{
      const pts=[];
      for(const r of loop){
        const cp=K.segmentPoints(data,r.edge),c=r.reversed?cp.slice().reverse():cp;
        pts.push(c[0],K.cubicPoint(c,0.25),K.cubicPoint(c,0.5),K.cubicPoint(c,0.75));
      }
      let ax=0,ay=0,az=0;
      for(let i=0;i<pts.length;i++){
        const p=pts[i],q=pts[(i+1)%pts.length];
        const px=p[0]-ref[0],py=p[1]-ref[1],pz=p[2]-ref[2];
        const qx=q[0]-ref[0],qy=q[1]-ref[1],qz=q[2]-ref[2];
        ax+=py*qz-pz*qy;ay+=pz*qx-px*qz;az+=px*qy-py*qx;
      }
      return [ax*0.5,ay*0.5,az*0.5];
    };
    const cellVol=(ci)=>{
      const fill=fills[ci];
      if(fill.loops.length>1){
        const l0=fill.loops[0],e0=data.segments[l0[0].edge],ref=data.vertices[l0[0].reversed?e0.b:e0.a];
        const a0=loopAreaVec(l0,ref);let nx=a0[0],ny=a0[1],nz=a0[2];
        for(let h=1;h<fill.loops.length;h++){
          const ah=loopAreaVec(fill.loops[h],ref);
          const sgn=(ah[0]*a0[0]+ah[1]*a0[1]+ah[2]*a0[2])>0?-1:1;
          nx+=sgn*ah[0];ny+=sgn*ah[1];nz+=sgn*ah[2];
        }
        const rx=ref[0]-origin[0],ry=ref[1]-origin[1],rz=ref[2]-origin[2];
        return (rx*nx+ry*ny+rz*nz)/3;
      }
      const loop=fill.loops[0],pts=[];
      for(const r of loop){
        const cp=K.segmentPoints(data,r.edge),c=r.reversed?cp.slice().reverse():cp;
        pts.push(c[0],K.cubicPoint(c,0.25),K.cubicPoint(c,0.5),K.cubicPoint(c,0.75));
      }
      const m=pts.length;if(m<3)return 0;
      let cx=0,cy=0,cz=0;for(const p of pts){cx+=p[0];cy+=p[1];cz+=p[2];}cx/=m;cy/=m;cz/=m;
      const ox=cx-origin[0],oy=cy-origin[1],oz=cz-origin[2];let vol=0;
      for(let i=0;i<m;i++){
        const a=pts[i],b=pts[(i+1)%m];
        const ax=a[0]-origin[0],ay=a[1]-origin[1],az=a[2]-origin[2];
        const bx=b[0]-origin[0],by=b[1]-origin[1],bz=b[2]-origin[2];
        vol+=(ox*(ay*bz-az*by)+oy*(az*bx-ax*bz)+oz*(ax*by-ay*bx))/6;
      }
      return vol;
    };
    for(const comp of comps){
      if(!comp.closed)continue;
      let vol=0;
      for(const ci of comp.cells)vol+=(flips[ci]?-1:1)*cellVol(ci);
      if(vol<0)for(const ci of comp.cells)flips[ci]^=1;
    }
    return {closed:allClosed,flips};
  }
  function fastPatchPentMVC(x,y,corners){
    const w=new Float64Array(5);let sum=0;
    for(let k=0;k<5;k++){
      const dx=FAST_PENT_VX[k]-x,dy=FAST_PENT_VY[k]-y,r=Math.hypot(dx,dy);
      if(r<1e-7)return [corners[k][0],corners[k][1]];
    }
    for(let k=0;k<5;k++){
      const prev=(k+4)%5,next=(k+1)%5;
      const vx=FAST_PENT_VX[k]-x,vy=FAST_PENT_VY[k]-y,r=Math.hypot(vx,vy);
      const px=FAST_PENT_VX[prev]-x,py=FAST_PENT_VY[prev]-y,rp=Math.hypot(px,py);
      const nx=FAST_PENT_VX[next]-x,ny=FAST_PENT_VY[next]-y,rn=Math.hypot(nx,ny);
      const t1=Math.tan(0.5*Math.acos(Math.max(-1,Math.min(1,(px*vx+py*vy)/(rp*r)))));
      const t2=Math.tan(0.5*Math.acos(Math.max(-1,Math.min(1,(vx*nx+vy*ny)/(r*rn)))));
      w[k]=(t1+t2)/r;sum+=w[k];
    }
    let u=0,v=0;for(let k=0;k<5;k++){const wk=w[k]/(sum||1);u+=wk*corners[k][0];v+=wk*corners[k][1];}
    return [u,v];
  }
  function fastPatchComputeHardEdges(data,fills,edgeMap,edgeSubdivs,edgeVert,partial=null){
    const K=FrameSpline.K(),dot=(a,b)=>a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
    const cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]];
    const unit=a=>{const l=Math.hypot(a[0],a[1],a[2]);return l>1e-12?[a[0]/l,a[1]/l,a[2]/l]:null;};
    const perp=(v,t)=>{const d=dot(v,t);return unit([v[0]-t[0]*d,v[1]-t[1]*d,v[2]-t[2]*d]);};
    const s5=t=>t*t*t*(10+t*(-15+6*t));
    const ownersMap=new Map(),seams=partial?new Set():null;
    if(partial)for(const ci of partial.jobs.cells)for(const r of fills[ci].loops[0])seams.add(r.edge);
    const nearby=seams&&partial.lod.incidence?new Set():null;
    if(nearby){
      const {starts,cells}=partial.lod.incidence;
      for(const id of seams){
        const i=edgeMap.get(id);
        for(let k=starts[i];k<starts[i+1];k++)nearby.add(cells[k]);
      }
    }
    for(const fi of nearby||fills.keys()){
      const fill=fills[fi];
      for(let li=0;li<fill.loops.length;li++){
        const loop=fill.loops[li];
        for(let ei=0;ei<loop.length;ei++){
          const r=loop[ei];
          if(seams&&!seams.has(r.edge))continue;
          let list=ownersMap.get(r.edge);if(!list)ownersMap.set(r.edge,list=[]);
          list.push({fi,li,ei,rev:!!r.reversed});
        }
      }
    }
    const planeNormals=new Map(),planarCache=new Map();
    const isPlanarCell=fi=>{
      if(planarCache.has(fi))return planarCache.get(fi);
      const fill=fills[fi],res=fill.loops.length>1||fastPatchCellIsPlanar(data,fill);
      planarCache.set(fi,res);return res;
    };
    const getPlaneNormal=fi=>{
      if(planeNormals.has(fi))return planeNormals.get(fi);
      const fill=fills[fi],pts=[];
      for(const r of fill.loops[0]){
        const cp=K.segmentPoints(data,r.edge),c=r.reversed?cp.slice().reverse():cp;
        pts.push(c[0],K.cubicPoint(c,0.25),K.cubicPoint(c,0.5),K.cubicPoint(c,0.75));
      }
      let nx=0,ny=0,nz=0;
      for(let i=0;i<pts.length;i++){
        const p=pts[i],q=pts[(i+1)%pts.length];
        nx+=(p[1]-q[1])*(p[2]+q[2]);ny+=(p[2]-q[2])*(p[0]+q[0]);nz+=(p[0]-q[0])*(p[1]+q[1]);
      }
      const n=unit([nx,ny,nz]);planeNormals.set(fi,n);return n;
    };
    const edgePts=(segId,rev)=>{
      const e=data.segments[segId],p0=data.vertices[e.a],p3=data.vertices[e.b],ha=e.ha||[0,0,0],hb=e.hb||[0,0,0];
      const p1=[p0[0]+ha[0],p0[1]+ha[1],p0[2]+ha[2]],p2=[p3[0]+hb[0],p3[1]+hb[1],p3[2]+hb[2]];
      return rev?[p3,p2,p1,p0]:[p0,p1,p2,p3];
    };
    const isQuadTrans=loop=>{
      if(loop.length!==4)return false;
      const e0=edgePts(loop[0].edge,!!loop[0].reversed),e2=edgePts(loop[2].edge,!loop[2].reversed);
      const d0=[e2[0][0]-e0[0][0],e2[0][1]-e0[0][1],e2[0][2]-e0[0][2]];
      const sc=Math.max(1e-9,Math.hypot(e0[3][0]-e0[0][0],e0[3][1]-e0[0][1],e0[3][2]-e0[0][2]),Math.hypot(...d0));
      for(let k=1;k<4;k++)if(Math.hypot(e2[k][0]-e0[k][0]-d0[0],e2[k][1]-e0[k][1]-d0[1],e2[k][2]-e0[k][2]-d0[2])>1e-4*sc)return false;
      const e1=edgePts(loop[1].edge,!!loop[1].reversed),e3=edgePts(loop[3].edge,!loop[3].reversed);
      const d1=[e1[0][0]-e3[0][0],e1[0][1]-e3[0][1],e1[0][2]-e3[0][2]];
      for(let k=1;k<4;k++)if(Math.hypot(e1[k][0]-e3[k][0]-d1[0],e1[k][1]-e3[k][1]-d1[1],e1[k][2]-e3[k][2]-d1[2])>1e-4*sc)return false;
      return true;
    };
    const pairs=[];
    if(partial){
      const {lod}=partial,keep=lod.patchHardEdges,skip=new Set(),key=(u,v)=>Math.min(u,v)+'|'+Math.max(u,v);
      const oldVert=(i,j)=>j===0?edgeVert(i,false,0):j===lod.edgeSubdivs[i]?
        edgeVert(i,false,edgeSubdivs[i]):lod.edgeVertOffset[i]+j-1;
      for(const id of seams){
        const i=edgeMap.get(id);
        for(let j=0;j<lod.edgeSubdivs[i];j++)skip.add(key(oldVert(i,j),oldVert(i,j+1)));
      }
      let remap=null;
      if(lod.edgeSubdivs!==edgeSubdivs){
        const first=lod.edgeVertOffset[0];
        remap=new Uint32Array(first+lod.knotCount);
        for(let v=0;v<first;v++)remap[v]=v;
        for(let i=0;i<edgeSubdivs.length;i++)if(lod.edgeSubdivs[i]===edgeSubdivs[i])
          for(let k=1;k<edgeSubdivs[i];k++)remap[oldVert(i,k)]=edgeVert(i,false,k);
      }
      for(let j=0;j<keep.length;j+=2){
        const u=keep[j],v=keep[j+1];
        if(!skip.has(key(u,v)))pairs.push(remap?[remap[u],remap[v]]:[u,v]);
      }
    }
    const gridTangent=(owner,id)=>{
      const loop=fills[owner.fi].loops[owner.li];
      const e=data.segments[loop[owner.ei].edge];
      const dir=(e.a===id)!==owner.rev?-1:1;
      const side=data.segments[loop[(owner.ei+dir+loop.length)%loop.length].edge];
      const forward=side.a===id;
      const handle=forward?side.ha:side.hb;
      return unit(handle)||unit(data.vertices[forward?side.b:side.a].map((x,i)=>x-data.vertices[id][i]));
    };
    for(const [segId,owners]of ownersMap){
      if(owners.length!==2||owners[0].fi===owners[1].fi)continue;
      const eid=edgeMap.get(segId),n=edgeSubdivs[eid];if(!n)continue;
      const e=data.segments[segId],pa=data.vertices[e.a],pb=data.vertices[e.b];
      const grid=fills[owners[0].fi].grid;
      if(grid&&grid===fills[owners[1].fi].grid&&owners.every(o=>fills[o.fi].loops[0].length===4)){
        const joins=[e.a,e.b].map(id=>{
          const a=gridTangent(owners[0],id),b=gridTangent(owners[1],id);
          const tangent=unit(id===e.a?e.ha:e.hb)||unit(pb.map((x,i)=>x-pa[i]));
          if(!a||!b||!tangent)return null;
          const u=perp(a,tangent),v=perp(b,tangent);
          return u&&v?dot(u,v):null;
        });
        if(joins.every(d=>d!=null&&d< -0.99999999))continue;
        if(grid==='lathe'&&joins.every(d=>d!=null&&d>-0.9999998)&&Math.abs(joins[0]-joins[1])<1e-7){
          for(let j=0;j<n;j++){
            const u=edgeVert(eid,false,j),v=edgeVert(eid,false,j+1);
            if(u!==v)pairs.push(u<v?[u,v]:[v,u]);
          }
          continue;
        }
      }
      const canonFlip=!fastPatchIsCanonical(pa,pb);
      const cPts=edgePts(segId,canonFlip);
      const Ts=[],Us=[],Ws=[],cum=[0];
      let prevP=cPts[0],prevT=fastPatchBezTangent(cPts[0],cPts[1],cPts[2],cPts[3],0);
      const ref=Math.abs(prevT[0])<0.9?[1,0,0]:[0,1,0];
      let prevU=perp(ref,prevT)||[0,0,1];
      Ts.push(prevT);Us.push(prevU);Ws.push(cross(prevT,prevU));
      for(let i=1;i<=FAST_RMF_N;i++){
        const t=i/FAST_RMF_N,p=fastPatchBezEval(cPts[0],cPts[1],cPts[2],cPts[3],t),T=fastPatchBezTangent(cPts[0],cPts[1],cPts[2],cPts[3],t);
        cum.push(cum[i-1]+Math.hypot(p[0]-prevP[0],p[1]-prevP[1],p[2]-prevP[2]));
        const v1=[p[0]-prevP[0],p[1]-prevP[1],p[2]-prevP[2]],c1=dot(v1,v1);
        let uL=prevU,tL=prevT;
        if(c1>1e-18){const ku=2*dot(v1,prevU)/c1,kt=2*dot(v1,prevT)/c1;uL=[prevU[0]-ku*v1[0],prevU[1]-ku*v1[1],prevU[2]-ku*v1[2]];tL=[prevT[0]-kt*v1[0],prevT[1]-kt*v1[1],prevT[2]-kt*v1[2]];}
        const v2=[T[0]-tL[0],T[1]-tL[1],T[2]-tL[2]],c2=dot(v2,v2);
        let U=uL;if(c2>1e-18){const k=2*dot(v2,uL)/c2;U=[uL[0]-k*v2[0],uL[1]-k*v2[1],uL[2]-k*v2[2]];}
        U=perp(U,T)||prevU;
        Ts.push(T);Us.push(U);Ws.push(cross(T,U));prevP=p;prevT=T;prevU=U;
      }
      const totLen=cum[FAST_RMF_N];
      const arcToT=sArc=>{
        if(sArc<=0)return 0;if(sArc>=1||totLen<=1e-12)return sArc>=1?1:sArc;
        const tgt=sArc*totLen;
        for(let i=1;i<=FAST_RMF_N;i++)if(cum[i]>=tgt){const dl=cum[i]-cum[i-1],f=dl>1e-12?(tgt-cum[i-1])/dl:0;return (i-1+f)/FAST_RMF_N;}
        return 1;
      };
      const rmfAt=t=>{
        const x=Math.max(0,Math.min(FAST_RMF_N,t*FAST_RMF_N)),i0=Math.min(FAST_RMF_N-1,Math.floor(x)),f=x-i0;
        const T=unit([Ts[i0][0]*(1-f)+Ts[i0+1][0]*f,Ts[i0][1]*(1-f)+Ts[i0+1][1]*f,Ts[i0][2]*(1-f)+Ts[i0+1][2]*f])||Ts[i0];
        const U=perp([Us[i0][0]*(1-f)+Us[i0+1][0]*f,Us[i0][1]*(1-f)+Us[i0+1][1]*f,Us[i0][2]*(1-f)+Us[i0+1][2]*f],T)||Us[i0];
        return {T,U,W:cross(T,U)};
      };
      const collapsedCache=new Map();
      const getCollapsed=fi=>{
        if(collapsedCache.has(fi))return collapsedCache.get(fi);
        const groups=fastPatchCollapseCollinearSides(data,fills[fi].loops[0]);
        collapsedCache.set(fi,groups);return groups;
      };
      const mkTransverse=owner=>{
        const fill=fills[owner.fi],loop=fill.loops[owner.li];
        if(isPlanarCell(owner.fi)){
          const N=getPlaneNormal(owner.fi);
          const flipSign=owner.rev!==canonFlip;
          return N?(sArc=>{const {T}=rmfAt(arcToT(sArc));const v=unit(cross(N,T));return v&&flipSign?[-v[0],-v[1],-v[2]]:v;}):null;
        }
        const groups=getCollapsed(owner.fi),sides=groups.length;
        let gIdx=groups.findIndex(g=>g.refs.some(r=>r.edge===segId));
        if(gIdx<0)return null;
        const curG=groups[gIdx],prevG=groups[(gIdx+sides-1)%sides],nextG=groups[(gIdx+1)%sides];
        const rev=owner.rev,sameAsCanon=(rev===canonFlip);
        const ePrev=prevG.cp,eNext=nextG.cp,lPts=curG.cp;
        const tPrevEnd=fastPatchBezTangent(ePrev[0],ePrev[1],ePrev[2],ePrev[3],1);
        const dStart=[-tPrevEnd[0],-tPrevEnd[1],-tPrevEnd[2]];
        const dEnd=fastPatchBezTangent(eNext[0],eNext[1],eNext[2],eNext[3],0);
        const tL0=fastPatchBezTangent(lPts[0],lPts[1],lPts[2],lPts[3],0),tL1=fastPatchBezTangent(lPts[0],lPts[1],lPts[2],lPts[3],1);
        let vStart=perp(dStart,tL0),vEnd=perp(dEnd,tL1);
        if(!vStart||!vEnd){
          const mid=fastPatchBezEval(lPts[0],lPts[1],lPts[2],lPts[3],0.5);
          const oppG=groups[(gIdx+Math.floor(sides/2))%sides],eOpp=oppG.cp;
          const oppP=fastPatchBezEval(eOpp[0],eOpp[1],eOpp[2],eOpp[3],0.5);
          const ch=[oppP[0]-mid[0],oppP[1]-mid[1],oppP[2]-mid[2]];
          if(!vStart)vStart=perp(ch,tL0)||vEnd;
          if(!vEnd)vEnd=perp(ch,tL1)||vStart;
        }
        if(!vStart||!vEnd)return null;
        if(sides===4&&groups.every(g=>g.refs.length===1)&&isQuadTrans(loop)){
          const dir=dStart;
          return sArc=>{const {T}=rmfAt(arcToT(sArc));return perp(dir,T);};
        }
        const vc0=sameAsCanon?vStart:vEnd,vc1=sameAsCanon?vEnd:vStart;
        const a0=dot(vc0,Us[0]),b0=dot(vc0,Ws[0]),a1=dot(vc1,Us[FAST_RMF_N]),b1=dot(vc1,Ws[FAST_RMF_N]);
        const dAng=Math.atan2(a0*b1-b0*a1,a0*a1+b0*b1),ang0=Math.atan2(b0,a0);
        return sArc=>{
          const t=arcToT(sArc),{U,W}=rmfAt(t),ang=ang0+dAng*sArc;
          const ca=Math.cos(ang),sa=Math.sin(ang);
          return [U[0]*ca+W[0]*sa,U[1]*ca+W[1]*sa,U[2]*ca+W[2]*sa];
        };
      };
      const fn0=mkTransverse(owners[0]),fn1=mkTransverse(owners[1]);
      const knots=n>1?cadEdgeKnots(data,segId,n):null;
      const arcAt=t=>{
        const z=(canonFlip?1-t:t)*FAST_RMF_N,k=Math.min(FAST_RMF_N-1,Math.floor(z));
        const a=totLen>1e-12?(cum[k]+(z-k)*(cum[k+1]-cum[k]))/totLen:z/FAST_RMF_N;
        return canonFlip?1-a:a;
      };
      for(let j=0;j<n;j++){
        const startArc=j?arcAt(knots[j].t):0,endArc=j+1<n?arcAt(knots[j+1].t):1;
        let hard=false;
        if(!fn0||!fn1){hard=true;}
        else{
          for(const p of [0.25,0.5,0.75]){
            const sEdge=startArc+(endArc-startArc)*p,sCanon=canonFlip?1-sEdge:sEdge;
            const vA=fn0(sCanon),vB=fn1(sCanon);
            if(!vA||!vB||dot(vA,vB)>=0||Math.hypot(...cross(vA,vB))>5e-4){hard=true;break;}
          }
        }
        if(hard){
          const u=edgeVert(eid,false,j),v=edgeVert(eid,false,j+1);
          if(u!==v)pairs.push(u<v?[u,v]:[v,u]);
        }
      }
    }
    pairs.sort((a,b)=>a[0]-b[0]||a[1]-b[1]);
    const out=[];
    for(let i=0;i<pairs.length;i++)if(!i||pairs[i][0]!==pairs[i-1][0]||pairs[i][1]!==pairs[i-1][1])out.push(pairs[i][0],pairs[i][1]);
    return Uint32Array.from(out);
  }
  function compileFastPatchTopology(data,resolvedCells,optsOrN=0,patchUVArg=null){
    const opts=typeof optsOrN==='object'&&optsOrN!==null?optsOrN:{subdiv:optsOrN,lodScale:1,patchUV:patchUVArg};
    const mode=opts.mode==='organic'?'organic':(opts.mode==='cad'?'cad':((opts.subdiv??opts.fsubdiv??0)>0?'organic':'cad'));
    const rawSubdiv=Math.max(0,Math.min(FAST_PATCH_MAX_SUBDIV,Math.round(opts.subdiv??opts.fsubdiv??(mode==='organic'?6:0))));
    const lodScale=opts.lodScale>0?opts.lodScale:1;
    const patchUV=opts.patchUV??patchUVArg??null;
    const K=FrameSpline.K(),fills=resolvedCells.fills;
    const effOrgSubdiv=mode==='organic'?fastPatchOrganicEffectiveSubdiv(rawSubdiv||6,fills.length,lodScale):0;
    const cageVertIds=Object.keys(data.vertices),vertMap=new Map(cageVertIds.map((id,i)=>[id,i]));
    const cageEdgeIds=Object.keys(data.segments),edgeMap=new Map(cageEdgeIds.map((id,i)=>[id,i]));
    const Vcage=cageVertIds.length,Ecage=cageEdgeIds.length;
    const angular=mode==='cad'?new Array(Ecage):null;
    const reuse=opts.reuse,dirtyEdges=reuse?.lod.parameters?new Set(reuse.jobs.edges):null;
    const edgeEndpoints=new Uint32Array(Ecage*2),edgeSubdivs=new Uint32Array(Ecage),edgeVertOffset=new Uint32Array(Ecage);
    for(let i=0;i<Ecage;i++){
      const e=data.segments[cageEdgeIds[i]];
      edgeEndpoints[i*2]=vertMap.get(e.a);edgeEndpoints[i*2+1]=vertMap.get(e.b);
      edgeSubdivs[i]=dirtyEdges&&!dirtyEdges.has(i)?reuse.lod.edgeSubdivs[i]:
        angular?(angular[i]=cadEdgeKnots(data,e.id)).length-1:effOrgSubdiv;
    }
    let boundaryVertCount=Vcage,maxEdgeSubdiv=1;
    for(let i=0;i<Ecage;i++){
      const n=edgeSubdivs[i];if(n>maxEdgeSubdiv)maxEdgeSubdiv=n;
      edgeVertOffset[i]=boundaryVertCount;boundaryVertCount+=n-1;
    }
    const knotCount=angular?boundaryVertCount-Vcage:0;
    const knotT=new Float32Array(knotCount),knotEdge=new Uint32Array(knotCount),fractions=new Float64Array(knotCount);
    const parameters=opts.cacheParameters&&knotCount&&knotCount<=1048576?new Float64Array(knotCount):null;
    if(angular)for(let eid=0;eid<Ecage;eid++){
      const n=edgeSubdivs[eid];if(n===1)continue;
      const base=edgeVertOffset[eid]-Vcage,cp=K.segmentPoints(data,cageEdgeIds[eid]);
      let last=cp[0],len=0;
      for(let j=1;j<=n;j++){
        const t=j===n?1:angular[eid]?angular[eid][j].t:
          reuse.lod.parameters[reuse.lod.edgeVertOffset[eid]-Vcage+j-1];
        if(parameters&&j<n)parameters[base+j-1]=t;
        const p=j===n?cp[3]:K.cubicPoint(cp,t);
        len+=Math.hypot(p[0]-last[0],p[1]-last[1],p[2]-last[2]);last=p;
        if(j<n){const k=base+j-1;knotT[k]=t;knotEdge[k]=eid;fractions[k]=len;}
      }
      if(len>0)for(let k=base;k<base+n-1;k++)fractions[k]/=len;
    }
    const edgeFraction=(eid,rev,j,n)=>{
      if(!angular||!j||j===n)return j/n;
      const f=fractions[edgeVertOffset[eid]-Vcage+(rev?n-j:j)-1];
      return rev?1-f:f;
    };
    let nextVert=boundaryVertCount;
    const edgeVert=(eid,rev,k)=>{
      const n=edgeSubdivs[eid];
      if(k===0)return rev?edgeEndpoints[eid*2+1]:edgeEndpoints[eid*2];
      if(k===n)return rev?edgeEndpoints[eid*2]:edgeEndpoints[eid*2+1];
      const idx=rev?(n-k):k;
      return edgeVertOffset[eid]+(idx-1);
    };
    const cageSubEdgeMap=new Map(),pairKey=(a,b)=>a<b?a*67108864+b:b*67108864+a;
    let totalCageSubEdges=0;for(let eid=0;eid<Ecage;eid++)totalCageSubEdges+=edgeSubdivs[eid];
    const cageEdgePairs=new Uint32Array(totalCageSubEdges*2),cageEdgeRefs=new Uint32Array(totalCageSubEdges*2);
    let cseAt=0;
    for(let eid=0;eid<Ecage;eid++){
      const n=edgeSubdivs[eid],idStr=cageEdgeIds[eid];
      for(let k=0;k<n;k++){
        const va=edgeVert(eid,false,k),vb=edgeVert(eid,false,k+1);
        cageSubEdgeMap.set(pairKey(va,vb),[idStr,k]);
        cageEdgePairs[cseAt*2]=va;cageEdgePairs[cseAt*2+1]=vb;
        cageEdgeRefs[cseAt*2]=eid;cageEdgeRefs[cseAt*2+1]=k;
        cseAt++;
      }
    }
    const ringEdges=opts.ringEdges;
    const {closed,flips}=ringEdges?{closed:true,flips:new Uint8Array(fills.length)}:fastPatchClosedOrient(data,fills);
    const posWritten=new Uint8Array(boundaryVertCount);
    const jobOffsets=[],cellDefsList=[],aliasTasksList=[],indicesList=[],renderIndicesList=[],faceRanges=[],cellRanges=new Array(fills.length),uvList=patchUV?[]:null,virtualEdges=[];
    const addAlias=(ci,v,u,w)=>{
      let wp=0;
      if(v>=boundaryVertCount){wp=0x80000000;}
      else if(!posWritten[v]){posWritten[v]=1;wp=0x80000000;}
      const aid=aliasTasksList.length/4;
      aliasTasksList.push((ci|wp)>>>0,v,fastPatchF2U(u),fastPatchF2U(w));
      return aid;
    };
    const emitTri=(v0,a0,v1,a1,v2,a2,flip,uv0=null,uv1=null,uv2=null)=>{
      if(flip){indicesList.push(v0,v2,v1);renderIndicesList.push(a0,a2,a1);if(uvList)uvList.push(uv0[0],uv0[1],uv2[0],uv2[1],uv1[0],uv1[1]);}
      else{indicesList.push(v0,v1,v2);renderIndicesList.push(a0,a1,a2);if(uvList)uvList.push(uv0[0],uv0[1],uv1[0],uv1[1],uv2[0],uv2[1]);}
    };
    const stitchStrip=(oV,oA,oUV,oT,iV,iA,iUV,iT,flip,trim=0)=>{
      let i=trim,j=0;const oMax=oV.length-1-trim,iMax=iV.length-1;
      while(i<oMax||j<iMax){
        if(j===iMax){
          emitTri(oV[i],oA[i],oV[i+1],oA[i+1],iV[j],iA[j],flip,oUV?oUV[i]:null,oUV?oUV[i+1]:null,iUV?iUV[j]:null);
          i++;
        }else if(i===oMax){
          emitTri(oV[i],oA[i],iV[j+1],iA[j+1],iV[j],iA[j],flip,oUV?oUV[i]:null,iUV?iUV[j+1]:null,iUV?iUV[j]:null);
          j++;
        }else if(oT[i]+oT[i+1]<=iT[j]+iT[j+1]+1e-9){
          emitTri(oV[i],oA[i],oV[i+1],oA[i+1],iV[j],iA[j],flip,oUV?oUV[i]:null,oUV?oUV[i+1]:null,iUV?iUV[j]:null);
          i++;
        }else{
          emitTri(oV[i],oA[i],iV[j+1],iA[j+1],iV[j],iA[j],flip,oUV?oUV[i]:null,iUV?iUV[j+1]:null,iUV?iUV[j]:null);
          j++;
        }
      }
    };
    const getCellUV=(ci,fill,sides)=>{
      if(!patchUV)return null;
      const entry=patchUV.byIndex?.[ci]??patchUV.byKey?.get(fill.edgeKey)??null;
      if(entry&&entry.length>=sides)return entry;
      return Array.from({length:sides},(_,k)=>sides===4?[[0,0],[1,0],[1,1],[0,1]][k]:sides===3?[[0,0],[1,0],[0,1]][k]:sides===2?[[0,0],[1,0]][k]:[0.5+0.45*FAST_PENT_VX[k],0.5+0.45*FAST_PENT_VY[k]]);
    };
    const sampleCache=new Map();
    const sampleEdgeArc=id=>{
      let s=sampleCache.get(id);if(s)return s;
      const eid=edgeMap.get(id),n=edgeSubdivs[eid],e=data.segments[id];
      s=mode==='cad'?cadEdgeSamples(data,id,n):organicEdgeSamples(data.vertices[e.a],data.vertices[e.b],e.ha||[0,0,0],e.hb||[0,0,0],n);
      sampleCache.set(id,s);return s;
    };
    const chains=new Map(),ordinals=new Map();
    const sweepGrid=loop=>{
      if(!chains.size)for(const q of data.sequences){
        chains.set(q.id,q);
        q.segments.forEach((id,k)=>ordinals.set(id,k));
      }
      const rows=loop.map(r=>chains.get(data.segments[r.edge].sequence));
      if(rows.includes(undefined)||new Set(rows).size!==4)return false;
      const matches=(i,j)=>{
        const a=rows[i],b=rows[j],n=a.segments.length;
        if(n!==b.segments.length||!!a.closed!==!!b.closed)return false;
        const s=ordinals.get(loop[i].edge),t=ordinals.get(loop[j].edge);
        return s===t||s+t===n-1;
      };
      return (rows[0].segments.length>1||rows[1].segments.length>1)&&matches(0,2)&&matches(1,3);
    };
    const emitCurvedCell=(fi,fill,flip,groups=null)=>{
      const rawLoop=fill.loops[0];
      const gList=groups||rawLoop.map(r=>{const e=data.segments[r.edge];return {refs:[r],startVert:r.reversed?e.b:e.a,endVert:r.reversed?e.a:e.b};});
      jobOffsets.push(aliasTasksList.length/4,indicesList.length);
      const sides=gList.length,firstTri=indicesList.length/3,firstVert=nextVert;
      const ci=cellDefsList.length/8,packed=[0,0,0,0,0],S=[];
      for(let k=0;k<sides;k++){
        const g=gList[k];
        if(g.refs.length===1){
          const r=g.refs[0],eid=edgeMap.get(r.edge),rev=!!r.reversed,n=edgeSubdivs[eid];
          packed[k]=((eid<<1)|(rev?1:0))>>>0;
          S.push({n,merged:false,vert:i=>edgeVert(eid,rev,i),param:i=>edgeFraction(eid,rev,i,n)});
        }else{
          const vEid=Ecage+virtualEdges.length;virtualEdges.push([g.startVert,g.endVert]);
          packed[k]=(vEid<<1)>>>0;
          const cV=[],cT=[],p0=data.vertices[g.startVert],p3=data.vertices[g.endVert];
          const sx=p3[0]-p0[0],sy=p3[1]-p0[1],sz=p3[2]-p0[2],s2=Math.max(1e-18,sx*sx+sy*sy+sz*sz);
          for(const r of g.refs){
            const eid=edgeMap.get(r.edge),rev=!!r.reversed,rn=edgeSubdivs[eid],samps=sampleEdgeArc(r.edge);
            for(let j=cV.length?1:0;j<=rn;j++){
              cV.push(edgeVert(eid,rev,j));
              const pt=samps[rev?rn-j:j].position;
              cT.push(Math.max(0,Math.min(1,((pt[0]-p0[0])*sx+(pt[1]-p0[1])*sy+(pt[2]-p0[2])*sz)/s2)));
            }
          }
          cT[0]=0;cT[cT.length-1]=1;
          const n=cV.length-1;
          S.push({n,merged:true,vert:i=>cV[i],param:i=>cT[i]});
        }
      }
      const anyMerged=S.some(s=>s.merged);
      cellDefsList.push(sides,flip,packed[0],packed[1],packed[2],packed[3],packed[4],angular&&sides===4&&!anyMerged&&sweepGrid(rawLoop)?1:0);
      const cUV=getCellUV(fi,fill,sides);
      if(sides===4){
        const n0=S[0].n,n1=S[1].n,n2=S[2].n,n3=S[3].n;
        const uvQ=(u,v)=>cUV?[(1-u)*(1-v)*cUV[0][0]+u*(1-v)*cUV[1][0]+u*v*cUV[2][0]+(1-u)*v*cUV[3][0],(1-u)*(1-v)*cUV[0][1]+u*(1-v)*cUV[1][1]+u*v*cUV[2][1]+(1-u)*v*cUV[3][1]]:null;
        const ruledCell=(n1===1&&n3===1)!==(n0===1&&n2===1);
        const rawTwistMin=mode==='organic'||ruledCell?1:fastPatchQuadTwistMin(data,gList.map(g=>g.refs[0]),0);
        const twistMin=lodScale<1&&rawTwistMin>1?Math.max(1,Math.round(rawTwistMin*lodScale)):rawTwistMin;
        const interior=n=>angular&&n>1&&lodScale<1?Math.max(2,Math.round(n*lodScale)):n;
        const nu=Math.max(interior(Math.max(n0,n2)),twistMin),nv=Math.max(interior(Math.max(n1,n3)),twistMin);
        const cv0=[S[0].vert(0),S[1].vert(0),S[2].vert(0),S[3].vert(0)];
        const regular=nu>1&&nv>1&&!anyMerged&&n0===nu&&n2===nu&&n1===nv&&n3===nv;
        const followEdges=angular&&!anyMerged&&nu>1&&nv>1&&Math.max(n0,n1,n2,n3)>1;
        if(followEdges)cellDefsList[ci*8+1]|=2;
        const graded=followEdges&&((n0===1)!==(n2===1))&&((n1===1)!==(n3===1));
        if(graded)cellDefsList[ci*8+1]|=4|(n1===1?8:0)|(n2===1?16:0);
        const ca0=regular?null:[addAlias(ci,cv0[0],0,0),addAlias(ci,cv0[1],1,0),addAlias(ci,cv0[2],1,1),addAlias(ci,cv0[3],0,1)];
        const cuv0=cUV&&!regular?[uvQ(0,0),uvQ(1,0),uvQ(1,1),uvQ(0,1)]:null;
        const outerSide=(sideObj,cS,cE,uFn,vFn)=>{
          const oV=[cv0[cS]],oA=[ca0[cS]],oU=cUV?[cuv0[cS]]:null,oT=[0];
          for(let k=1;k<sideObj.n;k++){const t=sideObj.param(k),v=sideObj.vert(k);oV.push(v);oA.push(addAlias(ci,v,uFn(t),vFn(t)));if(cUV)oU.push(uvQ(uFn(t),vFn(t)));oT.push(followEdges?k/sideObj.n:t);}
          oV.push(cv0[cE]);oA.push(ca0[cE]);if(cUV)oU.push(cuv0[cE]);oT.push(1);
          return [oV,oA,oU,oT];
        };
        if(nu===1&&nv===1){
          const v0=cv0[0],v1=cv0[1],v2=cv0[2],v3=cv0[3],[a0,a1,a2,a3]=ca0;
          const u0=uvQ(0,0),u1=uvQ(1,0),u2=uvQ(1,1),u3=uvQ(0,1);
          const b02=cageSubEdgeMap.has(pairKey(v0,v2)),b13=cageSubEdgeMap.has(pairKey(v1,v3));
          if(!b02){emitTri(v0,a0,v1,a1,v2,a2,flip,u0,u1,u2);emitTri(v0,a0,v2,a2,v3,a3,flip,u0,u2,u3);}
          else if(!b13){emitTri(v0,a0,v1,a1,v3,a3,flip,u0,u1,u3);emitTri(v1,a1,v2,a2,v3,a3,flip,u1,u2,u3);}
          else {
            const vc = nextVert++, ac = addAlias(ci, vc, 0.5, 0.5), uc = uvQ(0.5, 0.5);
            emitTri(v0, a0, v1, a1, vc, ac, flip, u0, u1, uc);
            emitTri(v1, a1, v2, a2, vc, ac, flip, u1, u2, uc);
            emitTri(v2, a2, v3, a3, vc, ac, flip, u2, u3, uc);
            emitTri(v3, a3, v0, a0, vc, ac, flip, u3, u0, uc);
          }
        }else if(nv===1){
          const [bV,bA,bUV,bT]=outerSide(S[0],0,1,t=>t,()=>0);
          const top=outerSide(S[2],2,3,t=>1-t,()=>1);
          const tV=top[0].slice().reverse(),tA=top[1].slice().reverse(),tUV=top[2]?top[2].slice().reverse():null,tT=top[3].map(t=>1-t).reverse();
          stitchStrip(bV,bA,bUV,bT,tV,tA,tUV,tT,flip);
        }else if(nu===1){
          const [rV,rA,rUV,rT]=outerSide(S[1],1,2,()=>1,t=>t);
          const left=outerSide(S[3],3,0,()=>0,t=>1-t);
          const lV=left[0].slice().reverse(),lA=left[1].slice().reverse(),lUV=left[2]?left[2].slice().reverse():null,lT=left[3].map(t=>1-t).reverse();
          stitchStrip(rV,rA,rUV,rT,lV,lA,lUV,lT,flip);
        }else if(regular){
          const nx1=nu+1,gv=new Uint32Array(nx1*(nv+1)),ga=new Uint32Array(nx1*(nv+1)),guv=cUV?new Float32Array(nx1*(nv+1)*2):null;
          for(let j=0;j<=nv;j++)for(let i=0;i<=nu;i++){
            let v;
            if(j===0)v=S[0].vert(i);else if(i===nu)v=S[1].vert(j);
            else if(j===nv)v=S[2].vert(nu-i);else if(i===0)v=S[3].vert(nv-j);
            else v=nextVert++;
            const idx=j*nx1+i,u=i/nu,vt=j/nv;gv[idx]=v;ga[idx]=addAlias(ci,v,u,vt);
            if(cUV){const uv=uvQ(u,vt);guv[idx*2]=uv[0];guv[idx*2+1]=uv[1];}
          }
          const uvOf=idx=>cUV?[guv[idx*2],guv[idx*2+1]]:null;
          for(let j=0;j<nv;j++)for(let i=0;i<nu;i++){
            const a=j*nx1+i,b=a+1,c=b+nx1,d=a+nx1;
            emitTri(gv[a],ga[a],gv[b],ga[b],gv[c],ga[c],flip,uvOf(a),uvOf(b),uvOf(c));
            emitTri(gv[a],ga[a],gv[c],ga[c],gv[d],ga[d],flip,uvOf(a),uvOf(c),uvOf(d));
          }
        }else{
          const outer=[
            outerSide(S[0],0,1,t=>t,()=>0),
            outerSide(S[1],1,2,()=>1,t=>t),
            outerSide(S[2],2,3,t=>1-t,()=>1),
            outerSide(S[3],3,0,()=>0,t=>1-t)
          ];
          let inset=1;
          while(graded&&2*(inset+1)<=Math.min(nu,nv)){
            const w=nu-2*inset,h=nv-2*inset,limit=2**inset;
            if(w<=limit&&h<=limit)break;
            const point=(i,j)=>{
              const u=i/nu,t=j/nv,v=nextVert++;
              return [v,addAlias(ci,v,u,t),uvQ(u,t)];
            };
            const x=nu-inset,y=nv-inset;
            const corners=[point(inset,inset),point(x,inset),point(x,y),point(inset,y)];
            for(let k=0;k<4;k++){
              const length=k%2?h:w,total=k%2?nv:nu,n=Math.min(length,S[k].n*limit);
              const V=[],A=[],U=cUV?[]:null,T=[];
              for(let j=0;j<=n;j++){
                const d=length*j/n;
                const [v,a,uv]=!j?corners[k]:j===n?corners[(k+1)%4]:
                  k===0?point(inset+d,inset):k===1?point(x,inset+d):
                  k===2?point(x-d,y):point(inset,y-d);
                V.push(v);A.push(a);if(U)U.push(uv);T.push((inset+d)/total);
              }
              stitchStrip(...outer[k],V,A,U,T,flip);
              outer[k]=[V,A,U,T];
            }
            inset++;
          }
          const iw=nu-inset,ih=nv-inset,width=iw-inset+1,height=ih-inset+1;
          const gi=(i,j)=>(j-inset)*width+i-inset;
          const gV=new Uint32Array(width*height),gA=new Uint32Array(width*height),gU=cUV?new Array(width*height):null;
          for(let j=inset;j<=ih;j++)for(let i=inset;i<=iw;i++){
            const u=i/nu,vt=j/nv,v=nextVert++,k=gi(i,j);
            gV[k]=v;gA[k]=addAlias(ci,v,u,vt);if(cUV)gU[k]=uvQ(u,vt);
          }
          const crossDiagonal=graded&&((n0===1)===(n3===1));
          const tri=(a,b,c)=>emitTri(gV[a],gA[a],gV[b],gA[b],gV[c],gA[c],flip,gU?.[a],gU?.[b],gU?.[c]);
          for(let j=inset;j<ih;j++)for(let i=inset;i<iw;i++){
            const a=gi(i,j),b=a+1,c=b+width,d=a+width;
            if(crossDiagonal){tri(a,b,d);tri(b,c,d);}
            else{tri(a,b,c);tri(a,c,d);}
          }
          const chain=pts=>{
            const V=[],A=[],U=cUV?[]:null,T=[];
            for(const [i,j,t] of pts){const k=gi(i,j);V.push(gV[k]);A.push(gA[k]);if(cUV)U.push(gU[k]);T.push(t);}
            return [V,A,U,T];
          };
          const inner=[[],[],[],[]];
          for(let i=inset;i<=iw;i++)inner[0].push([i,inset,i/nu]);
          for(let j=inset;j<=ih;j++)inner[1].push([iw,j,j/nv]);
          for(let i=iw;i>=inset;i--)inner[2].push([i,ih,1-i/nu]);
          for(let j=ih;j>=inset;j--)inner[3].push([inset,j,1-j/nv]);
          for(let s=0;s<4;s++){
            const o=outer[s],q=chain(inner[s]);
            stitchStrip(o[0],o[1],o[2],o[3],q[0],q[1],q[2],q[3],flip);
          }
        }
      }else if(sides===3){
        const n0=S[0].n,n1=S[1].n,n2=S[2].n;
        const uvT=(w1,w2)=>cUV?[(1-w1-w2)*cUV[0][0]+w1*cUV[1][0]+w2*cUV[2][0],(1-w1-w2)*cUV[0][1]+w1*cUV[1][1]+w2*cUV[2][1]]:null;
        if(!anyMerged&&n0===n1&&n1===n2){
          if(angular&&n0>1)cellDefsList[ci*8+1]|=2;
          const M=n0,m1=M+1,gv=new Uint32Array(m1*m1),ga=new Uint32Array(m1*m1),guv=cUV?new Float32Array(m1*m1*2):null;
          for(let j=0;j<=M;j++)for(let i=0;i<=M-j;i++){
            let v;
            if(j===0)v=S[0].vert(i);else if(i+j===M)v=S[1].vert(j);
            else if(i===0)v=S[2].vert(M-j);else v=nextVert++;
            const idx=j*m1+i,w1=j===0?S[0].param(i):i+j===M?1-S[1].param(j):i/M,
              w2=i===0?1-S[2].param(M-j):i+j===M?S[1].param(j):j/M;
            gv[idx]=v;ga[idx]=addAlias(ci,v,w1,w2);
            if(cUV){const uv=uvT(w1,w2);guv[idx*2]=uv[0];guv[idx*2+1]=uv[1];}
          }
          const uvOf=idx=>cUV?[guv[idx*2],guv[idx*2+1]]:null;
          for(let j=0;j<M;j++)for(let i=0;i<M-j;i++){
            const a=j*m1+i,b=a+1,c=a+m1,d=b+m1;
            emitTri(gv[a],ga[a],gv[b],ga[b],gv[c],ga[c],flip,uvOf(a),uvOf(b),uvOf(c));
            if(i+j<M-1)emitTri(gv[b],ga[b],gv[d],ga[d],gv[c],ga[c],flip,uvOf(b),uvOf(d),uvOf(c));
          }
        }else if((n0===1&&n1===1)||(n1===1&&n2===1)||(n2===1&&n0===1)){
          const s=n0>1?0:n1>1?1:2;
          const oppCorner=(s+2)%3,oppBary=[[0,0],[1,0],[0,1]][oppCorner];
          const vOpp=S[oppCorner].vert(0),aOpp=addAlias(ci,vOpp,oppBary[0],oppBary[1]),uvOpp=uvT(oppBary[0],oppBary[1]);
          const cA=[[0,0],[1,0],[0,1]][s],cB=[[0,0],[1,0],[0,1]][(s+1)%3],nS=S[s].n;
          const sV=[],sA=[],sU=cUV?[]:null;
          for(let k=0;k<=nS;k++){
            const t=S[s].param(k),w1=cA[0]+(cB[0]-cA[0])*t,w2=cA[1]+(cB[1]-cA[1])*t,v=S[s].vert(k);
            sV.push(v);sA.push(addAlias(ci,v,w1,w2));if(cUV)sU.push(uvT(w1,w2));
          }
          for(let k=0;k<nS;k++)emitTri(sV[k],sA[k],sV[k+1],sA[k+1],vOpp,aOpp,flip,cUV?sU[k]:null,cUV?sU[k+1]:null,uvOpp);
        }else{
          const cv=[S[0].vert(0),S[1].vert(0),S[2].vert(0)];
          const ca=[addAlias(ci,cv[0],0,0),addAlias(ci,cv[1],1,0),addAlias(ci,cv[2],0,1)];
          const cuv=cUV?[uvT(0,0),uvT(1,0),uvT(0,1)]:null;
          const mkSide=(sideObj,cS,cE,w1Fn,w2Fn)=>{
            const oV=[cv[cS]],oA=[ca[cS]],oU=cUV?[cuv[cS]]:null,oT=[0];
            for(let k=1;k<sideObj.n;k++){const t=sideObj.param(k),v=sideObj.vert(k);oV.push(v);oA.push(addAlias(ci,v,w1Fn(t),w2Fn(t)));if(cUV)oU.push(uvT(w1Fn(t),w2Fn(t)));oT.push(angular&&!anyMerged?k/sideObj.n:t);}
            oV.push(cv[cE]);oA.push(ca[cE]);if(cUV)oU.push(cuv[cE]);oT.push(1);
            return [oV,oA,oU,oT];
          };
          const prevRing=[
            mkSide(S[0],0,1,t=>t,()=>0),
            mkSide(S[1],1,2,t=>1-t,t=>t),
            mkSide(S[2],2,0,()=>0,t=>1-t)
          ];
          const median=n0+n1+n2-Math.min(n0,n1,n2)-Math.max(n0,n1,n2);
          const M=Math.max(3,Math.round(median*lodScale)),stride=M+1;
          const gv=new Uint32Array(stride*M),ga=new Uint32Array(stride*M),gu=cUV?[]:null;
          if(angular&&!anyMerged)cellDefsList[ci*8+1]|=2;
          for(let j=1;j<M-1;j++)for(let i=1;i<M-j;i++){
            const k=j*stride+i;
            gv[k]=nextVert++;ga[k]=addAlias(ci,gv[k],i/M,j/M);
            if(gu)gu[k]=uvT(i/M,j/M);
          }
          const tri=(a,b,c)=>emitTri(gv[a],ga[a],gv[b],ga[b],gv[c],ga[c],flip,gu?.[a],gu?.[b],gu?.[c]);
          for(let j=1;j<M-2;j++)for(let i=1;i<M-1-j;i++){
            const a=j*stride+i,b=a+1,c=a+stride;
            tri(a,b,c);
            if(i+j<M-2)tri(b,c+1,c);
          }
          const trim=!anyMerged&&Math.min(n0,n1,n2)>1?1:0;
          for(let k=0;k<3;k++){
            const [ov,oa,ou,ot]=prevRing[k],iv=[],ia=[],iu=gu?[]:null,it=[];
            for(let x=1;x<M-1;x++){
              const idx=k===0?stride+x:k===1?x*stride+M-1-x:(M-1-x)*stride+1;
              iv.push(gv[idx]);ia.push(ga[idx]);if(iu)iu.push(gu[idx]);it.push((x+trim*0.5)/M);
            }
            if(trim){
              const prev=prevRing[(k+2)%3],j=prev[0].length-2;
              emitTri(ov[0],oa[0],ov[1],oa[1],prev[0][j],prev[1][j],flip,ou?.[0],ou?.[1],prev[2]?.[j]);
              emitTri(prev[0][j],prev[1][j],ov[1],oa[1],iv[0],ia[0],flip,prev[2]?.[j],ou?.[1],iu?.[0]);
            }
            stitchStrip(ov,oa,ou,ot,iv,ia,iu,it,flip,trim);
          }
        }
      }else if(sides===5){
        const ns=S.map(s=>s.n);
        const uvPent=(x,y)=>cUV?fastPatchPentMVC(x,y,cUV):null;
        const vC=nextVert++,aC=addAlias(ci,vC,0,0),uvC=uvPent(0,0);
        const uniform=!anyMerged&&ns.every(n=>n===ns[0])&&(!angular||ns[0]===1);
        if(uniform&&ns[0]%2===0){
          const subdiv=ns[0],M=subdiv/2,mX=[],mY=[],spokeV=[],spokeA=[],spokeUV=[];
          for(let k=0;k<5;k++){
            const nk=(k+1)%5;mX[k]=0.5*(FAST_PENT_VX[k]+FAST_PENT_VX[nk]);mY[k]=0.5*(FAST_PENT_VY[k]+FAST_PENT_VY[nk]);
            const sv=new Uint32Array(M+1),sa=new Uint32Array(M+1),suv=cUV?[]:null;
            sv[0]=vC;sa[0]=aC;if(cUV)suv.push(uvC);
            for(let r=1;r<M;r++){const x=mX[k]*r/M,y=mY[k]*r/M,v=nextVert++;sv[r]=v;sa[r]=addAlias(ci,v,x,y);if(cUV)suv.push(uvPent(x,y));}
            const mv=S[k].vert(M);sv[M]=mv;sa[M]=addAlias(ci,mv,mX[k],mY[k]);if(cUV)suv.push(uvPent(mX[k],mY[k]));
            spokeV.push(sv);spokeA.push(sa);spokeUV.push(suv);
          }
          for(let k=0;k<5;k++){
            const prev=(k+4)%5,m1=M+1,gv=new Uint32Array(m1*m1),ga=new Uint32Array(m1*m1),guv=cUV?[]:null;
            for(let t=0;t<=M;t++)for(let s=0;s<=M;s++){
              const idx=t*m1+s,fs=s/M,ft=t/M;
              const x=(1-fs)*(1-ft)*FAST_PENT_VX[k]+fs*(1-ft)*mX[k]+(1-fs)*ft*mX[prev];
              const y=(1-fs)*(1-ft)*FAST_PENT_VY[k]+fs*(1-ft)*mY[k]+(1-fs)*ft*mY[prev];
              let v,a,uv;
              if(s===M&&t===M){v=vC;a=aC;uv=uvC;}
              else if(s===M){v=spokeV[k][M-t];a=spokeA[k][M-t];uv=cUV?spokeUV[k][M-t]:null;}
              else if(t===M){v=spokeV[prev][M-s];a=spokeA[prev][M-s];uv=cUV?spokeUV[prev][M-s]:null;}
              else if(t===0){v=S[k].vert(s);a=addAlias(ci,v,x,y);uv=uvPent(x,y);}
              else if(s===0){v=S[prev].vert(subdiv-t);a=addAlias(ci,v,x,y);uv=uvPent(x,y);}
              else{v=nextVert++;a=addAlias(ci,v,x,y);uv=uvPent(x,y);}
              gv[idx]=v;ga[idx]=a;if(cUV)guv[idx]=uv;
            }
            for(let t=0;t<M;t++)for(let s=0;s<M;s++){
              const a=t*m1+s,b=a+1,c=b+m1,d=a+m1;
              emitTri(gv[a],ga[a],gv[b],ga[b],gv[c],ga[c],flip,cUV?guv[a]:null,cUV?guv[b]:null,cUV?guv[c]:null);
              emitTri(gv[a],ga[a],gv[c],ga[c],gv[d],ga[d],flip,cUV?guv[a]:null,cUV?guv[c]:null,cUV?guv[d]:null);
            }
          }
        }else if(uniform&&ns[0]===1){
          const cv=[],ca=[],cuv=[];
          for(let k=0;k<5;k++){const v=S[k].vert(0);cv.push(v);ca.push(addAlias(ci,v,FAST_PENT_VX[k],FAST_PENT_VY[k]));cuv.push(uvPent(FAST_PENT_VX[k],FAST_PENT_VY[k]));}
          for(let k=0;k<5;k++){const nk=(k+1)%5;emitTri(cv[k],ca[k],cv[nk],ca[nk],vC,aC,flip,cuv[k],cuv[nk],uvC);}
        }else{
          const cv=[],ca=[],cuv=[];
          for(let k=0;k<5;k++){const v=S[k].vert(0);cv.push(v);ca.push(addAlias(ci,v,FAST_PENT_VX[k],FAST_PENT_VY[k]));cuv.push(uvPent(FAST_PENT_VX[k],FAST_PENT_VY[k]));}
          let prevRing=[];
          for(let k=0;k<5;k++){
            const nk=(k+1)%5,n=ns[k],oV=[cv[k]],oA=[ca[k]],oU=cUV?[cuv[k]]:null,oT=[0];
            for(let j=1;j<n;j++){
              const f=S[k].param(j),x=FAST_PENT_VX[k]+(FAST_PENT_VX[nk]-FAST_PENT_VX[k])*f,y=FAST_PENT_VY[k]+(FAST_PENT_VY[nk]-FAST_PENT_VY[k])*f;
              const v=S[k].vert(j);oV.push(v);oA.push(addAlias(ci,v,x,y));if(cUV)oU.push(uvPent(x,y));oT.push(f);
            }
            oV.push(cv[nk]);oA.push(ca[nk]);if(cUV)oU.push(cuv[nk]);oT.push(1);
            prevRing.push([oV,oA,oU,oT]);
          }
          const schedule=[];
          let cur=ns.slice();
          while(schedule.length<16){
            const hi=Math.max(...cur),lo=Math.min(...cur);
            if(hi<=1)break;
            const mid=Math.max(lo,Math.ceil(hi/2));
            const next=cur.map(c=>hi===lo?Math.max(1,Math.ceil(c/2)):(c>mid?Math.max(mid,Math.ceil(c/2)):Math.min(mid,c*2)));
            if(next.every((v,k)=>v===cur[k]))break;
            cur=next;schedule.push(cur);
            if(cur.every(c=>c===1))break;
          }
          const R=schedule.length+1;
          for(let r=1;r<=schedule.length;r++){
            const sc=(R-r)/R,rc=schedule[r-1];
            const rv=[],ra=[],ruv=cUV?[]:null;
            for(let k=0;k<5;k++){const x=sc*FAST_PENT_VX[k],y=sc*FAST_PENT_VY[k],v=nextVert++;rv.push(v);ra.push(addAlias(ci,v,x,y));if(cUV)ruv.push(uvPent(x,y));}
            const nextRing=[];
            for(let k=0;k<5;k++){
              const nk=(k+1)%5,cnt=rc[k];
              const sV=[rv[k]],sA=[ra[k]],sU=cUV?[ruv[k]]:null,sT=[0];
              for(let j=1;j<cnt;j++){
                const f=j/cnt,x=sc*(FAST_PENT_VX[k]+(FAST_PENT_VX[nk]-FAST_PENT_VX[k])*f),y=sc*(FAST_PENT_VY[k]+(FAST_PENT_VY[nk]-FAST_PENT_VY[k])*f);
                const v=nextVert++;sV.push(v);sA.push(addAlias(ci,v,x,y));if(cUV)sU.push(uvPent(x,y));sT.push(f);
              }
              sV.push(rv[nk]);sA.push(ra[nk]);if(cUV)sU.push(ruv[nk]);sT.push(1);
              nextRing.push([sV,sA,sU,sT]);
              stitchStrip(prevRing[k][0],prevRing[k][1],prevRing[k][2],prevRing[k][3],sV,sA,sU,sT,flip);
            }
            prevRing=nextRing;
          }
          for(let k=0;k<5;k++)stitchStrip(prevRing[k][0],prevRing[k][1],prevRing[k][2],prevRing[k][3],[vC],[aC],cUV?[uvC]:null,[0.5],flip);
        }
      }else if(sides===2){
        const n0=S[0].n,n1=S[1].n;
        const nu=Math.max(2,n0,n1),M=Math.max(2,Math.min(16,Math.ceil(nu/2)));
        const vStart=S[0].vert(0),vEnd=S[0].vert(n0);
        const aStart=addAlias(ci,vStart,0,0.5),aEnd=addAlias(ci,vEnd,1,0.5);
        const uvDig = (u, v) => cUV ? (cUV.length >= 4 ?
            [
            (1 - u) * (1 - v) * cUV[0][0] + u * (1 - v) * cUV[1][0] + u * v * cUV[2][0] +
              (1 - u) * v * cUV[3][0],
            (1 - u) * (1 - v) * cUV[0][1] + u * (1 - v) * cUV[1][1] + u * v * cUV[2][1] +
              (1 - u) * v * cUV[3][1]
          ] : [
            cUV[0][0] + (cUV[1][0] - cUV[0][0]) * u,
            cUV[0][1] + (cUV[1][1] - cUV[0][1]) * u + (v - 0.5) * 0.25 * Math.sin(Math.PI * u)
          ]) : null;
        const uvS=uvDig(0,0.5),uvE=uvDig(1,0.5);
        if(!angular&&!anyMerged&&n0===n1&&n0>=2){
          const m1=M+1,colsV=[],colsA=[],colsUV=[];
          for(let i=1;i<n0;i++){
            const cv=new Uint32Array(m1),ca=new Uint32Array(m1),cuv=[];
            for(let j=0;j<=M;j++){
              let v;if(j===0)v=S[0].vert(i);else if(j===M)v=S[1].vert(n0-i);else v=nextVert++;
              cv[j]=v;ca[j]=addAlias(ci,v,i/n0,j/M);cuv.push(uvDig(i/n0,j/M));
            }
            colsV.push(cv);colsA.push(ca);colsUV.push(cuv);
          }
          for(let j=0;j<M;j++)emitTri(vStart,aStart,colsV[0][j],colsA[0][j],colsV[0][j+1],colsA[0][j+1],flip,uvS,colsUV[0][j],colsUV[0][j+1]);
          for(let i=0;i<colsV.length-1;i++)for(let j=0;j<M;j++){
            emitTri(colsV[i][j],colsA[i][j],colsV[i+1][j],colsA[i+1][j],colsV[i+1][j+1],colsA[i+1][j+1],flip,colsUV[i][j],colsUV[i+1][j],colsUV[i+1][j+1]);
            emitTri(colsV[i][j],colsA[i][j],colsV[i+1][j+1],colsA[i+1][j+1],colsV[i][j+1],colsA[i][j+1],flip,colsUV[i][j],colsUV[i+1][j+1],colsUV[i][j+1]);
          }
          const last=colsV.length-1;
          for(let j=0;j<M;j++)emitTri(colsV[last][j],colsA[last][j],vEnd,aEnd,colsV[last][j+1],colsA[last][j+1],flip,colsUV[last][j],uvE,colsUV[last][j+1]);
        }else{
          const iw=nu-1,ih=M-1,inV=new Uint32Array(iw*ih),inA=new Uint32Array(iw*ih),inUV=cUV?new Array(iw*ih):null;
          for(let j=0;j<ih;j++)for(let i=0;i<iw;i++){
            const idx=j*iw+i,u=(i+1)/nu,vt=(j+1)/M,v=nextVert++;
            inV[idx]=v;inA[idx]=addAlias(ci,v,u,vt);if(cUV)inUV[idx]=uvDig(u,vt);
          }
          for(let j=0;j<ih-1;j++)for(let i=0;i<iw-1;i++){
            const a=j*iw+i,b=a+1,c=b+iw,d=a+iw;
            emitTri(inV[a],inA[a],inV[b],inA[b],inV[c],inA[c],flip,cUV?inUV[a]:null,cUV?inUV[b]:null,cUV?inUV[c]:null);
            emitTri(inV[a],inA[a],inV[c],inA[c],inV[d],inA[d],flip,cUV?inUV[a]:null,cUV?inUV[c]:null,cUV?inUV[d]:null);
          }
          for(let j=0;j<ih-1;j++){
            const a=j*iw,b=(j+1)*iw;emitTri(vStart,aStart,inV[a],inA[a],inV[b],inA[b],flip,uvS,cUV?inUV[a]:null,cUV?inUV[b]:null);
            const c=j*iw+(iw-1),d=(j+1)*iw+(iw-1);emitTri(inV[c],inA[c],vEnd,aEnd,inV[d],inA[d],flip,cUV?inUV[c]:null,uvE,cUV?inUV[d]:null);
          }
          const o0V=[vStart],o0A=[aStart],o0U=cUV?[uvS]:null,o0T=[0];
          for(let k=1;k<n0;k++){const u=S[0].param(k),v=S[0].vert(k);o0V.push(v);o0A.push(addAlias(ci,v,u,0));if(cUV)o0U.push(uvDig(u,0));o0T.push(u);}
          o0V.push(vEnd);o0A.push(aEnd);if(cUV)o0U.push(uvE);o0T.push(1);
          const o1V=[vEnd],o1A=[aEnd],o1U=cUV?[uvE]:null,o1T=[0];
          for(let k=1;k<n1;k++){const t=S[1].param(k),v=S[1].vert(k);o1V.push(v);o1A.push(addAlias(ci,v,1-t,1));if(cUV)o1U.push(uvDig(1-t,1));o1T.push(t);}
          o1V.push(vStart);o1A.push(aStart);if(cUV)o1U.push(uvS);o1T.push(1);
          const i0V=[],i0A=[],i0U=cUV?[]:null,i0T=[];for(let i=0;i<iw;i++){i0V.push(inV[i]);i0A.push(inA[i]);if(cUV)i0U.push(inUV[i]);i0T.push((i+1)/nu);}
          const i1V=[],i1A=[],i1U=cUV?[]:null,i1T=[];for(let i=iw-1;i>=0;i--){const idx=(ih-1)*iw+i;i1V.push(inV[idx]);i1A.push(inA[idx]);if(cUV)i1U.push(inUV[idx]);i1T.push(1-(i+1)/nu);}
          stitchStrip(o0V,o0A,o0U,o0T,i0V,i0A,i0U,i0T,flip);
          stitchStrip(o1V,o1A,o1U,o1T,i1V,i1A,i1U,i1T,flip);
        }
      }
      faceRanges[fi]=[firstTri,indicesList.length/3-firstTri];
      cellRanges[fi]=[firstVert,nextVert-firstVert];
    };
    const deferredFlatCaps=[];
    for(let fi=0;fi<fills.length;fi++){
      const fill=fills[fi],loop=fill.loops[0],sides=loop.length,flip=flips[fi];
      fill.edgeKey??=[...new Set(fill.loops.flatMap(l=>l.map(r=>r.edge)))].sort().join('|');
      if(!fastPatchUseFlatCap(data,fill,mode==='organic'?effOrgSubdiv:0,patchUV,edgeSubdivs,edgeMap)&&fill.loops.length===1){
        const groups=(mode==='cad'&&!fill.grid&&(sides>5||!fastPatchCellIsPlanar(data,fill)))?fastPatchCollapseCollinearSides(data,loop):null;
        const effSides=groups?groups.length:sides;
        if(effSides>=2&&effSides<=5){emitCurvedCell(fi,fill,flip,groups);continue;}
      }
      deferredFlatCaps.push({fi,fill,flip});
      faceRanges[fi]=[0,0];cellRanges[fi]=[0,0];
    }
    for(const {fi,fill,flip}of deferredFlatCaps){
      let built;
      try{built=K.buildSplineSurface.cell(data,{...fill,planar:true},10,sampleEdgeArc);}
      catch(err){
        if(fill.loops.length===1&&fill.loops[0].length>=2&&fill.loops[0].length<=5){emitCurvedCell(fi,fill,flip);continue;}
        throw err;
      }
      if(built.report?.builder!=='frame-planar'&&fill.loops.length===1&&fill.loops[0].length>=2&&fill.loops[0].length<=5){
        emitCurvedCell(fi,fill,flip);continue;
      }
      jobOffsets.push(aliasTasksList.length/4,indicesList.length);
      const firstTri=indicesList.length/3,firstVert=nextVert,capCi=cellDefsList.length/8;
      const bKeyToVert=new Map(),bVertToEdge=new Map();
      for(const loop of fill.loops)for(const r of loop){
        const eid=edgeMap.get(r.edge),e=data.segments[r.edge],n=edgeSubdivs[eid],samples=sampleEdgeArc(r.edge);
        for(let k=0;k<=n;k++){
          const bk=k===0?'v:'+e.a:k===n?'v:'+e.b:'s:'+r.edge+':'+k;
          const v=edgeVert(eid,false,k);bKeyToVert.set(bk,v);
          if(!bVertToEdge.has(v))bVertToEdge.set(v,[eid,k/n,samples[k].bezierT]);
        }
      }
      const boundaryMap=new Map(built.boundary.map(([bk,lv])=>[lv,bk]));
      const localToGlobal=new Uint32Array(built.positions.length/3);
      for(let lv=0;lv<localToGlobal.length;lv++){
        const bk=boundaryMap.get(lv),gv=bk!==undefined?bKeyToVert.get(bk):undefined;
        localToGlobal[lv]=gv!==undefined?gv:nextVert++;
      }
      let nA=0,nB=0,nC=0,bestArea=-1;
      for(let t=0;t<built.indices.length;t+=3){
        const a=built.indices[t],b=built.indices[t+1],c=built.indices[t+2];
        if(!bVertToEdge.has(localToGlobal[a])||!bVertToEdge.has(localToGlobal[b])||!bVertToEdge.has(localToGlobal[c]))continue;
        const ax=built.positions[a*3],ay=built.positions[a*3+1],az=built.positions[a*3+2];
        const ux=built.positions[b*3]-ax,uy=built.positions[b*3+1]-ay,uz=built.positions[b*3+2]-az;
        const vx=built.positions[c*3]-ax,vy=built.positions[c*3+1]-ay,vz=built.positions[c*3+2]-az;
        const area=Math.hypot(uy*vz-uz*vy,uz*vx-ux*vz,ux*vy-uy*vx);
        if(area>bestArea){bestArea=area;nA=localToGlobal[a];nB=localToGlobal[b];nC=localToGlobal[c];}
      }
      const infoA=bVertToEdge.get(nA)||[0,0,0],infoB=bVertToEdge.get(nB)||[0,0.5,0.5],infoC=bVertToEdge.get(nC)||[0,1,1];
      const qT=t=>Math.max(0,Math.min(65535,Math.round(t*65535)));
      cellDefsList.push(6,flip,(infoA[0]<<1)>>>0,(infoB[0]<<1)>>>0,(infoC[0]<<1)>>>0,qT(infoA[2]),qT(infoB[2]),qT(infoC[2]));
      const capAliases=new Uint32Array(localToGlobal.length);
      for(let lv=0;lv<localToGlobal.length;lv++){
        const gv=localToGlobal[lv],aid=aliasTasksList.length/4;
        if(gv<boundaryVertCount&&!posWritten[gv]){
          const info=bVertToEdge.get(gv);
          if(info){
            posWritten[gv]=1;
            aliasTasksList.push((capCi|0x80000000)>>>0,gv,fastPatchF2U(info[1]),(info[0]<<1)>>>0);
            capAliases[lv]=aid;continue;
          }
        }
        aliasTasksList.push(capCi>>>0,gv,0,0);capAliases[lv]=aid;
      }
      let minX=Infinity,maxX=-Infinity,minY=Infinity,maxY=-Infinity;
      if(uvList)for(let lv=0;lv<localToGlobal.length;lv++){const x=built.positions[lv*3],y=built.positions[lv*3+1];if(x<minX)minX=x;if(x>maxX)maxX=x;if(y<minY)minY=y;if(y>maxY)maxY=y;}
      const capUVOf=lv=>uvList?[(built.positions[lv*3]-minX)/Math.max(1e-6,maxX-minX),(built.positions[lv*3+1]-minY)/Math.max(1e-6,maxY-minY)]:null;
      for(let t=0;t<built.indices.length;t+=3){
        const a=built.indices[t],b=built.indices[t+1],c=built.indices[t+2];
        emitTri(localToGlobal[a],capAliases[a],localToGlobal[b],capAliases[b],localToGlobal[c],capAliases[c],flip,capUVOf(a),capUVOf(b),capUVOf(c));
      }
      faceRanges[fi]=[firstTri,indicesList.length/3-firstTri];
      cellRanges[fi]=[firstVert,nextVert-firstVert];
    }
    const vertexCount=nextVert,triangleCount=indicesList.length/3,aliasCount=aliasTasksList.length/4,gpuCellCount=cellDefsList.length/8;
    const ringCreases=()=>{
      const out=[];
      for(const id of ringEdges){
        const e=edgeMap.get(id);
        for(let k=0;k<edgeSubdivs[e];k++){
          const a=edgeVert(e,false,k),b=edgeVert(e,false,k+1);
          out.push([Math.min(a,b),Math.max(a,b)]);
        }
      }
      out.sort((a,b)=>a[0]-b[0]||a[1]-b[1]);
      const pairs=new Uint32Array(2*out.length);
      for(let j=0;j<out.length;j++){pairs[2*j]=out[j][0];pairs[2*j+1]=out[j][1];}
      return pairs;
    };
    const patchHardEdges=mode!=='cad'?new Uint32Array(0):ringEdges?ringCreases():fastPatchComputeHardEdges(data,fills,edgeMap,edgeSubdivs,edgeVert,
      !virtualEdges.length&&!deferredFlatCaps.length?reuse:null);
    const indices=Uint32Array.from(indicesList),renderIndices=Uint32Array.from(renderIndicesList);
    let uniqueEdges,lines,triWireFlags,wireMasks,lineStream,cageSubEdgeRefs;
    if(FrameWasmCore?.isReady?.()){
      const packed=FrameWasmCore.fastPatchWirePack(indices,cageEdgePairs,cageEdgeRefs);
      uniqueEdges=packed.uniqueEdges;lines=packed.lines;triWireFlags=packed.triWireFlags;wireMasks=packed.wireMasks;lineStream=packed.lineStream;
      cageSubEdgeRefs=[];const cse=packed.cageSubEdges;
      for(let i=0;i<cse.length;i+=3)cageSubEdgeRefs.push(cse[i],[cageEdgeIds[cse[i+1]],cse[i+2]]);
    }else{
      const edgeIndexMap=new Map(),linesList=[];triWireFlags=new Uint32Array(triangleCount);
      for(let f=0;f<triangleCount;f++){
        const a=indices[f*3],b=indices[f*3+1],c=indices[f*3+2];
        const k0=pairKey(b,c),k1=pairKey(c,a),k2=pairKey(a,b);
        let mask=0;
        if(cageSubEdgeMap.has(k0))mask|=1;
        if(cageSubEdgeMap.has(k1))mask|=2;
        if(cageSubEdgeMap.has(k2))mask|=4;
        triWireFlags[f]=mask;
        for(const [u,v,k]of [[b,c,k0],[c,a,k1],[a,b,k2]])if(!edgeIndexMap.has(k)){edgeIndexMap.set(k,linesList.length/2);linesList.push(u<v?u:v,u<v?v:u);}
      }
      uniqueEdges=linesList.length/2;const blocks=Math.ceil(uniqueEdges/32);
      wireMasks=new Uint32Array(1+triangleCount+blocks*2);const cageLineIndices=[];cageSubEdgeRefs=[];
      wireMasks[0]=1;wireMasks.set(triWireFlags,1);
      for(let e=0;e<uniqueEdges;e++){
        const a=linesList[e*2],b=linesList[e*2+1],ref=cageSubEdgeMap.get(pairKey(a,b));
        if(ref){wireMasks[1+triangleCount+(e>>5)]|=1<<(e&31);cageLineIndices.push(e*2,e*2+1);cageSubEdgeRefs.push(e,ref);}
      }
      lineStream=new Uint32Array(5+cageLineIndices.length);
      lineStream[0]=cageLineIndices.length;lineStream[1]=1;lineStream.set(cageLineIndices,5);
      lines=Uint32Array.from(linesList);
    }
    let diagSum=0;
    for(const fill of fills){
      let x0=Infinity,y0=Infinity,z0=Infinity,x1=-Infinity,y1=-Infinity,z1=-Infinity;
      for(const r of fill.loops[0]){const p=data.vertices[data.segments[r.edge].a];if(p[0]<x0)x0=p[0];if(p[1]<y0)y0=p[1];if(p[2]<z0)z0=p[2];if(p[0]>x1)x1=p[0];if(p[1]>y1)y1=p[1];if(p[2]>z1)z1=p[2];}
      diagSum+=Math.hypot(x1-x0,y1-y0,z1-z0);
    }
    const avgPatchSize=fills.length?diagSum/fills.length:10;
    const effSubdiv=mode==='organic'?effOrgSubdiv:Math.max(1,Math.round(maxEdgeSubdiv));
    jobOffsets.push(aliasCount,indicesList.length);
    let incidence=null;
    if(!virtualEdges.length&&!deferredFlatCaps.length&&jobOffsets.length===2*(gpuCellCount+1)){
      const starts=new Uint32Array(Ecage+1);
      for(let i=0;i<cellDefsList.length;i+=8){
        if(cellDefsList[i]>5)continue;
        for(let j=0;j<cellDefsList[i];j++)starts[1+(cellDefsList[i+2+j]>>>1)]++;
      }
      for(let i=1;i<=Ecage;i++)starts[i]+=starts[i-1];
      const cells=new Uint32Array(starts[Ecage]),cursor=starts.slice();
      for(let i=0;i<cellDefsList.length;i+=8){
        if(cellDefsList[i]>5)continue;
        for(let j=0;j<cellDefsList[i];j++)cells[cursor[cellDefsList[i+2+j]>>>1]++]=i/8;
      }
      if(cells.length===cellDefsList.reduce((n,x,j)=>j%8?n:n+x,0))
        incidence={starts,cells,offsets:Uint32Array.from(jobOffsets)};
    }
    const aliasTasks=new Uint32Array(aliasTasksList.length+(knotCount?4*Math.ceil((2*Ecage+knotCount)/4):0));
    aliasTasks.set(aliasTasksList);
    if(knotCount){
      const start=aliasCount*4+Ecage*2;
      for(let i=0;i<Ecage;i++){
        aliasTasks[4*aliasCount+2*i]=start+edgeVertOffset[i]-Vcage;
        aliasTasks[4*aliasCount+2*i+1]=edgeSubdivs[i];
      }
      for(let j=0;j<aliasTasksList.length;j+=4){
        const v=aliasTasks[j+1];
        if(!(aliasTasks[j]&0x80000000)||v<Vcage||v>=boundaryVertCount)continue;
        const k=v-Vcage;
        aliasTasks[j]=(0xc0000000|knotEdge[k])>>>0;
        aliasTasks[j+2]=start+k;
      }
      new Float32Array(aliasTasks.buffer,start*4,knotCount).set(knotT);
    }
    const allEdgeIds=virtualEdges.length?[...cageEdgeIds,...virtualEdges]:cageEdgeIds;
    let allEdgeEndpoints=edgeEndpoints;
    if(virtualEdges.length){
      allEdgeEndpoints=new Uint32Array((Ecage+virtualEdges.length)*2);
      allEdgeEndpoints.set(edgeEndpoints);
      for(let i=0;i<virtualEdges.length;i++){
        allEdgeEndpoints[(Ecage+i)*2]=vertMap.get(virtualEdges[i][0]);
        allEdgeEndpoints[(Ecage+i)*2+1]=vertMap.get(virtualEdges[i][1]);
      }
    }
    return {
      mode,subdiv:effSubdiv,rawSubdiv,lodScale,maxEdgeSubdiv,closed,vertexCount,triangleCount,aliasCount,gpuCellCount,uniqueEdges,avgPatchSize,
      cageVertIds,cageEdgeIds:allEdgeIds,edgeMap,edgeEndpoints:allEdgeEndpoints,edgeSubdivs,edgeVertOffset,patchHardEdges,
      cellDefs:Uint32Array.from(cellDefsList),aliasTasks,knotCount,incidence,parameters,
      indices,renderIndices,lines,wireMasks,triWireFlags,cageSubEdgeRefs,lineStream,
      faceRanges,cellRanges,uv:uvList?Float32Array.from(uvList):null
    };
  }

  return {
    FAST_PENT_VX,
    FAST_PENT_VY,
    FAST_RMF_N,
    FAST_PATCH_MAX_SUBDIV,
    FAST_PATCH_MAX_QUADS,
    fastPatchF2U,
    fastPatchIsCanonical,
    fastPatchEdgeIsStraight,
    fastPatchBezEval,
    fastPatchBezDeriv,
    fastPatchBezTangent,
    fastPatchOrganicEffectiveSubdiv,
    cadEdgeKnots,
    fastPatchEdgeSubdiv,
    cadEdgeSamples,
    organicEdgeSamples,
    fastPatchCellIsPlanar,
    fastPatchCollapseCollinearSides,
    fastPatchUseFlatCap,
    fastPatchQuadTwistMin,
    fastPatchSubdivKey,
    fastPatchClosedOrient,
    fastPatchPentMVC,
    fastPatchComputeHardEdges,
    compileFastPatchTopology
  };
}

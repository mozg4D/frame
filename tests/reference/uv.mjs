// Former PWA implementation retained only as an independent UV projection and statistics reference.
export function uvComputeStats(loops){
  let minU=Infinity,minV=Infinity,maxU=-Infinity,maxV=-Infinity,area=0,flipped=0,outOfRange=0;
  const vertToIslands=new Map(),parent=[];
  const find=x=>{while(parent[x]!==x){parent[x]=parent[parent[x]];x=parent[x];}return x;};
  const union=(a,b)=>{a=find(a);b=find(b);if(a!==b)parent[a]=b;};
  for(let i=0;i<loops.length;i++){
    parent.push(i);
    const pts=loops[i];if(!pts||pts.length<2)continue;
    let signed=0;
    for(let k=0;k<pts.length;k++){
      const p=pts[k],q=pts[(k+1)%pts.length];
      if(p[0]<minU)minU=p[0];if(p[0]>maxU)maxU=p[0];
      if(p[1]<minV)minV=p[1];if(p[1]>maxV)maxV=p[1];
      if(p[0]<-1e-5||p[0]>1+1e-5||p[1]<-1e-5||p[1]>1+1e-5)outOfRange++;
      signed+=p[0]*q[1]-q[0]*p[1];
      const vk=Math.round(p[0]*1e5)+':'+Math.round(p[1]*1e5);
      const prev=vertToIslands.get(vk);
      if(prev!==undefined)union(prev,i);else vertToIslands.set(vk,i);
    }
    signed*=0.5;
    if(signed<-1e-10)flipped++;
    area+=Math.abs(signed);
  }
  const roots=new Set();
  for(let i=0;i<loops.length;i++)if(loops[i]?.length)roots.add(find(i));
  return {
    bounds:Number.isFinite(minU)?{min:[minU,minV],max:[maxU,maxV]}:{min:[0,0],max:[1,1]},
    uvArea:area,flippedCount:flipped,outOfUnitRangeCount:outOfRange,islandCount:roots.size
  };
}
function uvProjectPolygonTo2D(pts){
  const k=pts.length;
  let nx=0,ny=0,nz=0,cx=0,cy=0,cz=0;
  for(let i=0;i<k;i++){
    const a=pts[i],b=pts[(i+1)%k];
    nx+=(a[1]-b[1])*(a[2]+b[2]);ny+=(a[2]-b[2])*(a[0]+b[0]);nz+=(a[0]-b[0])*(a[1]+b[1]);
    cx+=a[0];cy+=a[1];cz+=a[2];
  }
  cx/=k;cy/=k;cz/=k;
  let nLen=Math.hypot(nx,ny,nz);
  if(nLen<1e-12&&k>=2){
    const dx=pts[1][0]-pts[0][0],dy=pts[1][1]-pts[0][1],dz=pts[1][2]-pts[0][2],dl=Math.hypot(dx,dy,dz)||1;
    const ax=dx/dl,ay=dy/dl,az=dz/dl;
    const tx=Math.abs(ax)<0.9?1:0,ty=Math.abs(ax)<0.9?0:1,tz=0;
    const bx=ay*tz-az*ty,by=az*tx-ax*tz,bz=ax*ty-ay*tx,bl=Math.hypot(bx,by,bz)||1;
    return pts.map(p=>{const rx=p[0]-cx,ry=p[1]-cy,rz=p[2]-cz;return [rx*ax+ry*ay+rz*az,(rx*bx+ry*by+rz*bz)/bl];});
  }
  nx/=nLen||1;ny/=nLen||1;nz/=nLen||1;
  // Align U axis with first edge for neat quad orientation
  let ax=pts[1][0]-pts[0][0],ay=pts[1][1]-pts[0][1],az=pts[1][2]-pts[0][2];
  const ad=ax*nx+ay*ny+az*nz;ax-=nx*ad;ay-=ny*ad;az-=nz*ad;
  let aL=Math.hypot(ax,ay,az);
  if(aL<1e-10){const tx=Math.abs(nx)<0.9?1:0,ty=Math.abs(nx)<0.9?0:1;ax=ny*0-nz*ty;ay=nz*tx;az=nx*ty-ny*tx;aL=Math.hypot(ax,ay,az)||1;}
  ax/=aL;ay/=aL;az/=aL;
  const bx=ny*az-nz*ay,by=nz*ax-nx*az,bz=nx*ay-ny*ax;
  return pts.map(p=>{const rx=p[0]-cx,ry=p[1]-cy,rz=p[2]-cz;return [rx*ax+ry*ay+rz*az,rx*bx+ry*by+rz*bz];});
}
function uvPack2DCharts(charts,padding=0.01){
  // Shelf-pack 2D charts preserving exact relative 3D scale, normalized into [0,1]^2
  const rects=charts.map((pts,idx)=>{
    let minX=Infinity,minY=Infinity,maxX=-Infinity,maxY=-Infinity;
    for(const p of pts){if(p[0]<minX)minX=p[0];if(p[0]>maxX)maxX=p[0];if(p[1]<minY)minY=p[1];if(p[1]>maxY)maxY=p[1];}
    const w=Math.max(1e-5,maxX-minX),h=Math.max(1e-5,maxY-minY);
    return {idx,pts,minX,minY,w,h};
  });
  const totalArea=rects.reduce((s,r)=>s+r.w*r.h,0);
  const targetSide=Math.max(1e-4,Math.sqrt(totalArea)*1.18);
  const padWorld=targetSide*Math.max(0,Math.min(0.2,padding));
  rects.sort((a,b)=>b.h-a.h||b.w-a.w);
  let x=padWorld,y=padWorld,rowH=0,maxW=padWorld,maxH=padWorld;
  const placed=new Array(charts.length);
  for(const r of rects){
    if(x>padWorld&&x+r.w+padWorld>targetSide){x=padWorld;y+=rowH+padWorld;rowH=0;}
    placed[r.idx]={ox:x-r.minX,oy:y-r.minY};
    x+=r.w+padWorld;
    if(r.h>rowH)rowH=r.h;
    if(x>maxW)maxW=x;
    if(y+rowH+padWorld>maxH)maxH=y+rowH+padWorld;
  }
  const side=Math.max(maxW,maxH,1e-5);
  return charts.map((pts,i)=>pts.map(p=>[(p[0]+placed[i].ox)/side,(p[1]+placed[i].oy)/side]));
}
export function uvProjectPoints3D(loops3D,method,axis='y',padding=0.01,scale=1){
  if(!Number.isFinite(scale)||!(scale>0))throw Object.assign(Error('Invalid UV scale'),{code:'INVALID_ARGUMENT'});
  if(method==='grid'){
    const count=loops3D.length,cols=Math.max(1,Math.ceil(Math.sqrt(count))),rows=Math.max(1,Math.ceil(count/cols));
    const pad=Math.max(0,Math.min(0.4,padding));
    return loops3D.map((pts,i)=>{
      const col=i%cols,row=Math.floor(i/cols),k=pts.length;
      const u0=(col+pad)/cols,u1=(col+1-pad)/cols,v0=(row+pad)/rows,v1=(row+1-pad)/rows;
      if(k===4)return [[u0,v0],[u1,v0],[u1,v1],[u0,v1]];
      if(k===3)return [[u0,v0],[u1,v0],[(u0+u1)*0.5,v1]];
      if(k===2)return [[u0,(v0+v1)*0.5],[u1,(v0+v1)*0.5]];
      const cu=(u0+u1)*0.5,cv=(v0+v1)*0.5,ru=(u1-u0)*0.48,rv=(v1-v0)*0.48;
      return Array.from({length:k},(_,m)=>{const ang=-Math.PI/2+m*2*Math.PI/k;return [cu+Math.cos(ang)*ru,cv+Math.sin(ang)*rv];});
    });
  }
  if(method==='atlas'){
    return uvPack2DCharts(loops3D.map(uvProjectPolygonTo2D),padding);
  }
  // Global bounding box
  let min=[Infinity,Infinity,Infinity],max=[-Infinity,-Infinity,-Infinity];
  for(const pts of loops3D)for(const p of pts)for(let k=0;k<3;k++){if(p[k]<min[k])min[k]=p[k];if(p[k]>max[k])max[k]=p[k];}
  const center=[(min[0]+max[0])*0.5,(min[1]+max[1])*0.5,(min[2]+max[2])*0.5];
  const span=[Math.max(1e-5,max[0]-min[0]),Math.max(1e-5,max[1]-min[1]),Math.max(1e-5,max[2]-min[2])];
  if(method==='planar'){
    const ui=axis==='x'?2:0,vi=axis==='y'?2:1;
    const denom=Math.max(span[ui],span[vi])/scale;
    if(!(denom>0&&Number.isFinite(denom)))throw Object.assign(Error('UV projection scale overflows finite range'),{code:'INVALID_ARGUMENT'});
    const pad=Math.max(0,Math.min(0.4,padding)),avail=1-2*pad;
    return loops3D.map(pts=>pts.map(p=>[pad+((p[ui]-min[ui])/denom)*avail,pad+(1-((p[vi]-min[vi])/denom))*avail]));
  }
  if(method==='box'){
    // Pack 6 directional tiles into 3x2 non-overlapping grid
    const pad=Math.max(0,Math.min(0.2,padding)),sMax=Math.max(span[0],span[1],span[2])/scale;
    if(!(sMax>0&&Number.isFinite(sMax)))throw Object.assign(Error('UV projection scale overflows finite range'),{code:'INVALID_ARGUMENT'});
    const tw=(1-4*pad)/3,th=(1-3*pad)/2;
    return loops3D.map(pts=>{
      let nx=0,ny=0,nz=0;
      for(let i=0;i<pts.length;i++){const a=pts[i],b=pts[(i+1)%pts.length];nx+=(a[1]-b[1])*(a[2]+b[2]);ny+=(a[2]-b[2])*(a[0]+b[0]);nz+=(a[0]-b[0])*(a[1]+b[1]);}
      const ax=Math.abs(nx),ay=Math.abs(ny),az=Math.abs(nz);
      let tile=0,proj;
      if(ax>=ay&&ax>=az){tile=nx>=0?0:1;proj=p=>[(nx>=0?max[2]-p[2]:p[2]-min[2])/sMax,(max[1]-p[1])/sMax];}
      else if(ay>=az){tile=ny>=0?2:3;proj=p=>[(p[0]-min[0])/sMax,(ny>=0?p[2]-min[2]:max[2]-p[2])/sMax];}
      else{tile=nz>=0?4:5;proj=p=>[(nz>=0?p[0]-min[0]:max[0]-p[0])/sMax,(max[1]-p[1])/sMax];}
      const col=tile%3,row=Math.floor(tile/3),ox=pad+col*(tw+pad),oy=pad+row*(th+pad);
      return pts.map(p=>{const [u,v]=proj(p);return [ox+u*tw,oy+v*th];});
    });
  }
  if(method==='cylindrical'||method==='spherical'){
    const ai=axis==='x'?0:axis==='z'?2:1,bi=(ai+1)%3,ci=(ai+2)%3;
    return loops3D.map(pts=>{
      const raw=pts.map(p=>{
        const dx=p[bi]-center[bi],dy=p[ai]-center[ai],dz=p[ci]-center[ci];
        const u=(Math.atan2(dz,dx)/(2*Math.PI)+1)%1;
        const v=method==='spherical'
          ?(0.5-Math.asin(Math.max(-1,Math.min(1,dy/Math.max(1e-6,Math.hypot(dx,dy,dz)))))/Math.PI)
          :(1-(p[ai]-min[ai])/span[ai]);
        return [u*scale,v*scale];
      });
      // Fix seam wrap when a polygon crosses u=0/1
      let minU=Infinity,maxU=-Infinity;
      for(const p of raw){if(p[0]<minU)minU=p[0];if(p[0]>maxU)maxU=p[0];}
      if(maxU-minU>0.5*scale){for(const p of raw)if(p[0]<0.5*scale)p[0]+=scale;}
      return raw;
    });
  }
  return loops3D.map(pts=>pts.map((_,i)=>[i&1,i>>1]));
}

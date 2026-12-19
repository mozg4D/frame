// Frozen JS oracle from 99c68fe. Tests only. Runtime changes belong in the C++ core.
export function FramePolygonKernel(d){
  const EDGE_STRIDE=67108864;
  const key=(a,b)=>{const lo=a<b?a:b,hi=a<b?b:a;return hi<EDGE_STRIDE?lo*EDGE_STRIDE+hi:lo+':'+hi;};
  const fmtEdge=(a,b)=>a<b?a+':'+b:b+':'+a;
  const parseEdge=s=>{
    if(typeof s==='number')return s;
    if(typeof s!=='string')return -1;
    const sep=s.indexOf(':');if(sep<=0)return -1;
    const a=+s.slice(0,sep),b=+s.slice(sep+1);
    return Number.isInteger(a)&&Number.isInteger(b)&&a>=0&&b>=0?key(a,b):-1;
  };
  if(d.op==='delete'){
    const p=d.vertices,ix=d.indices,uv=d.uv,fTotal=(ix.length/3)|0,vTotal=(p.length/3)|0;
    const removed=new Uint8Array(fTotal),used=new Uint8Array(vTotal);
    const mode=d.mode;
    let faceMask=null,vertMask=null,endMask=null,edgeSet=null;
    if(mode==='polygon'){
      faceMask=new Uint8Array(fTotal);
      for(const f of d.removeFaces||[])if(f>=0&&f<fTotal)faceMask[f]=1;
    }else if(mode==='edge'){
      endMask=new Uint8Array(vTotal);edgeSet=new Set();
      for(const s of d.removeEdges||[]){
        if(typeof s!=='string')continue;
        const sep=s.indexOf(':');if(sep<=0)continue;
        const a=+s.slice(0,sep),b=+s.slice(sep+1);
        if(Number.isInteger(a)&&Number.isInteger(b)&&a>=0&&b>=0){
          if(a<vTotal)endMask[a]=1;if(b<vTotal)endMask[b]=1;
          edgeSet.add(key(a,b));
        }
      }
    }else{
      vertMask=new Uint8Array(vTotal);
      for(const v of d.removeVertices||[])if(v>=0&&v<vTotal)vertMask[v]=1;
    }
    let count=0;
    for(let f=0;f<fTotal;f++){
      const f3=f*3,a=ix[f3],b=ix[f3+1],c=ix[f3+2];
      const drop=mode==='polygon'?faceMask[f]!==0:
        mode==='edge'?((endMask[a]&&endMask[b]&&edgeSet.has(key(a,b)))||(endMask[b]&&endMask[c]&&edgeSet.has(key(b,c)))||(endMask[c]&&endMask[a]&&edgeSet.has(key(c,a)))):
        (vertMask[a]!==0||vertMask[b]!==0||vertMask[c]!==0);
      if(drop){removed[f]=1;continue;}
      count++;used[a]=used[b]=used[c]=1;
    }
    const sourceFaces=new Int32Array(count);
    if(count===fTotal){
      for(let f=0;f<fTotal;f++)sourceFaces[f]=f;
      return {vertices:p,indices:ix,uv,sourceFaces,vertexCount:vTotal,triangleCount:count,nativeExact:true};
    }
    const remap=new Uint32Array(vTotal);let vertexCount=0;
    for(let i=0;i<vTotal;i++)if(used[i])remap[i]=vertexCount++;
    const vertices=new Float32Array(vertexCount*3),indices=new Uint32Array(count*3),nextUV=uv?new Float32Array(count*6):null;
    for(let i=0;i<vTotal;i++)if(used[i]){
      const s=i*3,o=remap[i]*3;
      vertices[o]=p[s];vertices[o+1]=p[s+1];vertices[o+2]=p[s+2];
    }
    for(let f=0,j=0;f<fTotal;f++)if(!removed[f]){
      sourceFaces[j]=f;const f3=f*3,j3=j*3;
      indices[j3]=remap[ix[f3]];indices[j3+1]=remap[ix[f3+1]];indices[j3+2]=remap[ix[f3+2]];
      if(uv){const f6=f*6,j6=j*6;for(let k=0;k<6;k++)nextUV[j6+k]=uv[f6+k];}
      j++;
    }
    return {vertices,indices,uv:nextUV,sourceFaces,vertexCount,triangleCount:count,nativeExact:true};
  }
  if(d.op==='soft'){
    const p=d.vertices,ix=d.indices,vCount=(p.length/3)|0;
    if(!(d.radius>0)||!d.seeds?.length||d.seeds.some(i=>!Number.isInteger(i)||i<0||i>=vCount))
      throw Error('Soft Selection needs a positive radius and selected vertices');
    const deg=new Uint32Array(vCount);
    for(let i=0;i<ix.length;i++)deg[ix[i]]+=2;
    const adjOff=new Uint32Array(vCount+1);
    for(let v=0;v<vCount;v++)adjOff[v+1]=adjOff[v]+deg[v];
    const adjData=new Uint32Array(adjOff[vCount]),cur=new Uint32Array(adjOff);
    for(let i=0;i<ix.length;i+=3){
      const a=ix[i],b=ix[i+1],c=ix[i+2];
      adjData[cur[a]++]=b;adjData[cur[a]++]=c;
      adjData[cur[b]++]=c;adjData[cur[b]++]=a;
      adjData[cur[c]++]=a;adjData[cur[c]++]=b;
    }
    const distance=new Float64Array(vCount).fill(Infinity),mat=d.matrix,rad=d.radius;
    let hCap=Math.max(64,d.seeds.length*2),hDist=new Float64Array(hCap),hNode=new Uint32Array(hCap),hLen=0;
    const push=(v,n)=>{
      if(hLen===hCap){
        hCap*=2;
        const nd=new Float64Array(hCap),nn=new Uint32Array(hCap);
        nd.set(hDist);nn.set(hNode);hDist=nd;hNode=nn;
      }
      let i=hLen++;
      while(i>0){
        const j=(i-1)>>1;
        if(hDist[j]<=v)break;
        hDist[i]=hDist[j];hNode[i]=hNode[j];i=j;
      }
      hDist[i]=v;hNode[i]=n;
    };
    for(const n of d.seeds)if(distance[n]!==0){distance[n]=0;push(0,n);}
    while(hLen){
      const v=hDist[0],n=hNode[0],last=--hLen;
      if(last>0){
        const lv=hDist[last],ln=hNode[last];let i=0;
        while(i*2+1<last){
          let j=i*2+1;
          if(j+1<last&&hDist[j+1]<hDist[j])j++;
          if(lv<=hDist[j])break;
          hDist[i]=hDist[j];hNode[i]=hNode[j];i=j;
        }
        hDist[i]=lv;hNode[i]=ln;
      }
      if(v!==distance[n]||v>rad)continue;
      const n3=n*3,nx=p[n3],ny=p[n3+1],nz=p[n3+2],beg=adjOff[n],end=adjOff[n+1];
      for(let e=beg;e<end;e++){
        const q=adjData[e];
        if(q===n||distance[q]<=v)continue;
        const q3=q*3;
        let dx=nx-p[q3],dy=ny-p[q3+1],dz=nz-p[q3+2];
        if(mat){
          const tx=mat[0]*dx+mat[4]*dy+mat[8]*dz,ty=mat[1]*dx+mat[5]*dy+mat[9]*dz,tz=mat[2]*dx+mat[6]*dy+mat[10]*dz;
          dx=tx;dy=ty;dz=tz;
        }
        const next=v+Math.hypot(dx,dy,dz);
        if(next<distance[q]&&next<=rad){distance[q]=next;push(next,q);}
      }
    }
    const weights=new Float32Array(vCount),invR=Math.PI/rad;
    for(let i=0;i<vCount;i++)weights[i]=distance[i]>rad?0:.5+.5*Math.cos(distance[i]*invR);
    return {weights};
  }
  const readOnly=d.op==='boundary'||d.op==='availability'||d.op==='loop';
  let vLen=(d.vertices.length/3)|0,fLen=(d.indices.length/3)|0,ixLen=fLen*3;
  const hasUV=!readOnly&&!!d.uv;
  let p,ix,sources=null,uv=null,bvh=null;
  if(readOnly){
    p=d.vertices;ix=d.indices;
  }else{
    p=new Float64Array(Math.max(12,vLen*3+48));p.set(d.vertices,0);
    ix=new Uint32Array(Math.max(12,ixLen+48));ix.set(d.indices,0);
    sources=new Int32Array(Math.max(4,fLen+16));for(let i=0;i<fLen;i++)sources[i]=i;
    if(hasUV){uv=new Float64Array(Math.max(24,fLen*6+96));uv.set(d.uv,0);}
  }
  const point=i=>[p[i*3],p[i*3+1],p[i*3+2]],sub=(a,b)=>[a[0]-b[0],a[1]-b[1],a[2]-b[2]],
    dot=(a,b)=>a[0]*b[0]+a[1]*b[1]+a[2]*b[2],
    cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]],
    length=a=>Math.hypot(a[0],a[1],a[2]),
    addCoord=(x,y,z)=>{
      const id=vLen++,o=id*3;
      if(o+3>p.length){const next=new Float64Array(Math.max(o+3,p.length*2));next.set(p);p=next;}
      p[o]=x;p[o+1]=y;p[o+2]=z;
      return id;
    },
    add=pt=>addCoord(pt[0],pt[1],pt[2]);
  function ensureFaceCapacity(needFaces){
    if(needFaces*3>ix.length){
      const cap=Math.max(needFaces,ix.length);
      const nIx=new Uint32Array(cap*3);nIx.set(ix.subarray(0,ixLen));ix=nIx;
      const nSrc=new Int32Array(cap);nSrc.set(sources.subarray(0,fLen));sources=nSrc;
      if(hasUV){const nUv=new Float64Array(cap*6);nUv.set(uv.subarray(0,fLen*6));uv=nUv;}
    }
  }
  function append(tri,source=-1,cornerUV=null){
    ensureFaceCapacity(fLen+1);
    const fi=fLen++,i3=fi*3;ixLen=fLen*3;
    ix[i3]=tri[0];ix[i3+1]=tri[1];ix[i3+2]=tri[2];
    sources[fi]=source;
    if(hasUV){
      const i6=fi*6;
      if(cornerUV){for(let k=0;k<6;k++)uv[i6+k]=cornerUV[k];}
      else{for(let k=0;k<6;k++)uv[i6+k]=0;}
    }
    if(bvh&&fLen-bvh.indexed>128)bvh=null;
  }
  if(d.op==='addPoint'){
    const targetEdge=d.edge?parseEdge(d.edge):null;
    let edgeA=-1,edgeB=-1,v;
    if(d.edge){
      if(targetEdge!==-1){
        for(let i=0;i<ixLen;i+=3){
          const a0=ix[i],a1=ix[i+1],a2=ix[i+2];
          if(key(a0,a1)===targetEdge){edgeA=a0;edgeB=a1;break;}
          if(key(a1,a2)===targetEdge){edgeA=a1;edgeB=a2;break;}
          if(key(a2,a0)===targetEdge){edgeA=a2;edgeB=a0;break;}
        }
      }
      if(edgeA<0)throw Error('Unknown mesh edge');
      const t=d.t??.5;
      if(!(t>0&&t<1))throw Error('Edge point must lie strictly inside the edge');
      const lo=(edgeA<edgeB?edgeA:edgeB)*3,hi=(edgeA<edgeB?edgeB:edgeA)*3;
      v=addCoord(p[lo]+(p[hi]-p[lo])*t,p[lo+1]+(p[hi+1]-p[lo+1])*t,p[lo+2]+(p[hi+2]-p[lo+2])*t);
    }else{
      if(!Number.isInteger(d.face)||d.face<0||d.face>=fLen)throw Error('Choose a triangle');
      const w=d.barycentric||[1/3,1/3,1/3];
      if(w.length!==3||w.some(x=>!Number.isFinite(x)||x<=0)||Math.abs(w[0]+w[1]+w[2]-1)>1e-8)
        throw Error('Point must lie inside the triangle');
      const f3=d.face*3,i0=ix[f3]*3,i1=ix[f3+1]*3,i2=ix[f3+2]*3;
      v=addCoord(
        w[0]*p[i0]+w[1]*p[i1]+w[2]*p[i2],
        w[0]*p[i0+1]+w[1]*p[i1+1]+w[2]*p[i2+1],
        w[0]*p[i0+2]+w[1]*p[i1+2]+w[2]*p[i2+2]
      );
    }
    const oldFLen=fLen,before=ix.subarray(0,ixLen),oldSources=sources.subarray(0,oldFLen),oldUV=hasUV?uv.subarray(0,oldFLen*6):null;
    ix=new Uint32Array((oldFLen+4)*3);sources=new Int32Array(oldFLen+4);if(hasUV)uv=new Float64Array((oldFLen+4)*6);
    fLen=0;ixLen=0;
    const dt=d.t??.5;
    for(let f=0;f<oldFLen;f++){
      const f3=f*3,t0=before[f3],t1=before[f3+1],t2=before[f3+2],source=oldSources[f],f6=f*6;
      let k=-1;
      if(edgeA>=0){
        if(key(t0,t1)===targetEdge)k=0;
        else if(key(t1,t2)===targetEdge)k=1;
        else if(key(t2,t0)===targetEdge)k=2;
      }
      if(k>=0){
        const tri=[t0,t1,t2],a=tri[k],b=tri[(k+1)%3],c=tri[(k+2)%3],t=a<b?dt:1-dt;
        if(hasUV){
          const k2=k*2,n2=((k+1)%3)*2,c2=((k+2)%3)*2;
          const uu=oldUV[f6+k2]*(1-t)+oldUV[f6+n2]*t,vv=oldUV[f6+k2+1]*(1-t)+oldUV[f6+n2+1]*t;
          append([a,v,c],source,[oldUV[f6+k2],oldUV[f6+k2+1],uu,vv,oldUV[f6+c2],oldUV[f6+c2+1]]);
          append([v,b,c],source,[uu,vv,oldUV[f6+n2],oldUV[f6+n2+1],oldUV[f6+c2],oldUV[f6+c2+1]]);
        }else{
          append([a,v,c],source,null);
          append([v,b,c],source,null);
        }
      }else if(edgeA<0&&f===d.face){
        const w=d.barycentric||[1/3,1/3,1/3],tri=[t0,t1,t2];
        if(hasUV){
          const uu=w[0]*oldUV[f6]+w[1]*oldUV[f6+2]+w[2]*oldUV[f6+4];
          const vv=w[0]*oldUV[f6+1]+w[1]*oldUV[f6+3]+w[2]*oldUV[f6+5];
          for(let i=0;i<3;i++){
            const j=(i+1)%3;
            append([tri[i],tri[j],v],source,[oldUV[f6+i*2],oldUV[f6+i*2+1],oldUV[f6+j*2],oldUV[f6+j*2+1],uu,vv]);
          }
        }else{
          append([t0,t1,v],source,null);append([t1,t2,v],source,null);append([t2,t0,v],source,null);
        }
      }else{
        ensureFaceCapacity(fLen+1);
        const fi=fLen++,i3=fi*3;ixLen=fLen*3;
        ix[i3]=t0;ix[i3+1]=t1;ix[i3+2]=t2;sources[fi]=source;
        if(hasUV){const i6=fi*6;for(let j=0;j<6;j++)uv[i6+j]=oldUV[f6+j];}
      }
    }
    d.createdVertex=v;
    const outVerts=new Float32Array(vLen*3);for(let i=0,n=vLen*3;i<n;i++)outVerts[i]=p[i];
    const outUV=hasUV?new Float32Array(fLen*6):null;if(hasUV)for(let i=0,n=fLen*6;i<n;i++)outUV[i]=uv[i];
    return {
      vertices:outVerts,
      indices:ix.length===ixLen?ix:ix.slice(0,ixLen),
      uv:outUV,
      sourceFaces:sources.length===fLen?sources:sources.slice(0,fLen),
      vertexCount:vLen,
      triangleCount:fLen,
      nativeExact:true,
      createdVertex:v
    };
  }
  function cutCandidate(indices,at,q,line=d.line){
    const a=indices[at]*3,b=indices[at+1]*3,c=indices[at+2]*3,
      x0=Math.min(q[a],q[b],q[c]),x1=Math.max(q[a],q[b],q[c]),
      y0=Math.min(q[a+1],q[b+1],q[c+1]),y1=Math.max(q[a+1],q[b+1],q[c+1]);
    for(let i=1;i<line.length;i++){
      const A=line[i-1],B=line[i];
      if(Math.max(A[0],B[0])+.001>=x0&&Math.min(A[0],B[0])-.001<=x1&&
         Math.max(A[1],B[1])+.001>=y0&&Math.min(A[1],B[1])-.001<=y1)return true;
    }
    return false;
  }
  function topology(filterLine=null,screenBuf=null){
    if(d.op==='lineCut'){
      const edges=new Map();
      for(let i=0;i<ixLen;i+=3){
        if(!cutCandidate(ix,i,screenBuf,filterLine||d.line))continue;
        const face=(i/3)|0;
        for(let k=0;k<3;k++){
          const a=ix[i+k],b=ix[i+(k+1)%3],id=key(a,b);
          let e=edges.get(id);
          if(!e)edges.set(id,e={a,b,count:0,f0:face,faces:[]});
          e.count++;e.faces.push(face);
        }
      }
      return {edges,adj:null};
    }
    if(vLen>=EDGE_STRIDE){
      const edges=new Map(),adj=d.op==='loop'?Array.from({length:vLen},()=>[]):null;
      for(let i=0;i<ixLen;i+=3){
        const face=(i/3)|0;
        for(let k=0;k<3;k++){
          const a=ix[i+k],b=ix[i+(k+1)%3],id=key(a,b);
          let e=edges.get(id);
          if(!e){edges.set(id,e={a,b,count:1,f0:face});if(adj&&a!==b){adj[a].push(b);adj[b].push(a);}}
          else e.count++;
        }
      }
      return {edges,adj};
    }
    let tableSize=16;while(tableSize<=ixLen*2)tableSize<<=1;
    const mask=tableSize-1,slotKey=new Float64Array(tableSize),slotIdx=new Int32Array(tableSize);
    const maxE=Math.max(4,ixLen);
    let edgeA=new Uint32Array(maxE),edgeB=new Uint32Array(maxE),edgeF0=new Int32Array(maxE),edgeDeg=new Uint32Array(maxE),edgeLen=0;
    for(let i=0;i<ixLen;i+=3){
      const face=(i/3)|0,i0=ix[i],i1=ix[i+1],i2=ix[i+2];
      for(let k=0;k<3;k++){
        const a=k===0?i0:k===1?i1:i2,b=k===0?i1:k===1?i2:i0;
        const lo=a<b?a:b,hi=a<b?b:a,id1=lo*EDGE_STRIDE+hi+1;
        let slot=((Math.imul(lo,0x9e3779b1)^Math.imul(hi,0x85ebca6b))>>>0)&mask;
        while(true){
          const sk=slotKey[slot];
          if(sk===0){
            const ei=edgeLen++;
            slotKey[slot]=id1;slotIdx[slot]=ei;
            edgeA[ei]=a;edgeB[ei]=b;edgeF0[ei]=face;edgeDeg[ei]=1;
            break;
          }
          if(sk===id1){edgeDeg[slotIdx[slot]]++;break;}
          slot=(slot+1)&mask;
        }
      }
    }
    const edges={
      _typed:true,
      get(id){
        if(typeof id!=='number'||id<0)return undefined;
        const lo=(id/EDGE_STRIDE)|0,hi=id-lo*EDGE_STRIDE,id1=id+1;
        let slot=((Math.imul(lo,0x9e3779b1)^Math.imul(hi,0x85ebca6b))>>>0)&mask;
        while(true){
          const sk=slotKey[slot];
          if(sk===0)return undefined;
          if(sk===id1){const ei=slotIdx[slot];return {a:edgeA[ei],b:edgeB[ei],count:edgeDeg[ei],f0:edgeF0[ei]};}
          slot=(slot+1)&mask;
        }
      },
      has(id){return this.get(id)!==undefined;},
      boundaryEdges(){
        const out=[];
        for(let ei=0;ei<edgeLen;ei++)if(edgeDeg[ei]===1)out.push({a:edgeA[ei],b:edgeB[ei],count:1,f0:edgeF0[ei]});
        return out;
      }
    };
    let adj=null;
    if(d.op==='loop'){
      const deg=new Uint32Array(vLen);
      for(let ei=0;ei<edgeLen;ei++){const a=edgeA[ei],b=edgeB[ei];if(a!==b){deg[a]++;deg[b]++;}}
      const off=new Uint32Array(vLen+1);
      for(let v=0;v<vLen;v++)off[v+1]=off[v]+deg[v];
      const data=new Uint32Array(off[vLen]),cur=new Uint32Array(off);
      for(let ei=0;ei<edgeLen;ei++){const a=edgeA[ei],b=edgeB[ei];if(a!==b){data[cur[a]++]=b;data[cur[b]++]=a;}}
      adj={off,data};
    }
    return {edges,adj};
  }
  if(d.projection){
    const q=d.projection,m=q.matrix,r=q.rect,o=q.offset;
    d.screen=new Float64Array(d.vertices.length);
    for(let i=0;i<d.vertices.length;i+=3){
      const x=d.vertices[i],y=d.vertices[i+1],z=d.vertices[i+2],
        X=m[0]*x+m[3]*y+m[6]*z+m[9],Y=m[1]*x+m[4]*y+m[7]*z+m[10],
        Z=m[2]*x+m[5]*y+m[8]*z+m[11],depth=3.2-Z-o[2],
        pixels=r[3]*.5*(q.orthographic?q.zoom:q.focal/depth);
      d.screen[i]=r[0]+r[2]*.5+(X+o[0])*pixels;
      d.screen[i+1]=r[1]+r[3]*.5-(Y+o[1])*pixels;
      d.screen[i+2]=q.orthographic?1:depth;
    }
  }
  const {edges,adj}=d.op==='lineCut'?{edges:new Map(),adj:null}:topology();
  function triangulate(loop){
    const m=loop.length;
    if(m<3)throw Error('Boundary needs three vertices');
    const o0=loop[0]*3,ox=p[o0],oy=p[o0+1],oz=p[o0+2];
    const lx=new Float64Array(m),ly=new Float64Array(m),lz=new Float64Array(m);
    for(let i=0;i<m;i++){const v3=loop[i]*3;lx[i]=p[v3]-ox;ly[i]=p[v3+1]-oy;lz[i]=p[v3+2]-oz;}
    let nx=0,ny=0,nz=0;
    for(let i=0;i<m;i++){
      const j=(i+1)%m;
      nx+=ly[i]*lz[j]-lz[i]*ly[j];
      ny+=lz[i]*lx[j]-lx[i]*lz[j];
      nz+=lx[i]*ly[j]-ly[i]*lx[j];
    }
    const ax0=Math.abs(nx),ax1=Math.abs(ny),ax2=Math.abs(nz);
    const axis=ax0>=ax1&&ax0>=ax2?0:ax1>=ax2?1:2;
    const lu=axis===0?ly:axis===1?lz:lx,lv=axis===0?lz:axis===1?lx:ly;
    const sign=Math.sign(axis===0?nx:axis===1?ny:nz);
    if(!sign)throw Error('Degenerate boundary');
    if(m===3)return [[loop[0],loop[1],loop[2]]];
    const turn=(i,j,k)=>{
      const au=lu[i],av=lv[i],left=(lu[j]-au)*(lv[k]-av),right=(lv[j]-av)*(lu[k]-au);
      return Math.abs(left-right)<=8*Number.EPSILON*(Math.abs(left)+Math.abs(right))?0:Math.sign(left-right)*sign;
    };
    const prev=new Int32Array(m),next=new Int32Array(m),active=new Uint8Array(m).fill(1);
    const isConvex=new Int8Array(m),isEar=new Int8Array(m),blocker=new Int32Array(m).fill(-1);
    const blockedBy=new Array(m);
    for(let i=0;i<m;i++){prev[i]=(i+m-1)%m;next[i]=(i+1)%m;}
    let heap=new Int32Array(m*3+4),heapLen=0;
    const pushEar=v=>{
      if(heapLen===heap.length){const nh=new Int32Array(heap.length*2);nh.set(heap);heap=nh;}
      let i=heapLen++;
      while(i>0){const j=(i-1)>>1;if(heap[j]<=v)break;heap[i]=heap[j];i=j;}
      heap[i]=v;
    };
    const popEar=()=>{
      const top=heap[0],last=heap[--heapLen];
      if(heapLen>0){
        let i=0;
        while(i*2+1<heapLen){
          let j=i*2+1;if(j+1<heapLen&&heap[j+1]<heap[j])j++;
          if(last<=heap[j])break;
          heap[i]=heap[j];i=j;
        }
        heap[i]=last;
      }
      return top;
    };
    const classify=b=>{
      const a=prev[b],c=next[b];
      if(turn(a,b,c)<=0){isConvex[b]=0;isEar[b]=0;blocker[b]=-1;return;}
      isConvex[b]=1;
      const au=lu[a],av=lv[a],bu=lu[b],bv=lv[b],cu=lu[c],cv=lv[c];
      const minU=Math.min(au,bu,cu),maxU=Math.max(au,bu,cu),minV=Math.min(av,bv,cv),maxV=Math.max(av,bv,cv);
      const padU=(maxU-minU)*1e-12+1e-15,padV=(maxV-minV)*1e-12+1e-15;
      const loU=minU-padU,hiU=maxU+padU,loV=minV-padV,hiV=maxV+padV;
      for(let k=next[c];k!==a;k=next[k]){
        const ku=lu[k];if(ku<loU||ku>hiU)continue;
        const kv=lv[k];if(kv<loV||kv>hiV)continue;
        if(turn(a,b,k)>=0&&turn(b,c,k)>=0&&turn(c,a,k)>=0){
          isEar[b]=0;blocker[b]=k;
          (blockedBy[k]??=[]).push(b);
          return;
        }
      }
      isEar[b]=1;blocker[b]=-1;pushEar(b);
    };
    for(let i=0;i<m;i++)classify(i);
    const out=[];let rem=m;
    while(rem>3){
      let ear=-1;
      while(heapLen>0){const cand=popEar();if(active[cand]&&isEar[cand]===1){ear=cand;break;}}
      if(ear<0)throw Error('Boundary cannot be triangulated');
      const a=prev[ear],c=next[ear];
      out.push([loop[a],loop[ear],loop[c]]);
      active[ear]=0;isEar[ear]=0;next[a]=c;prev[c]=a;rem--;
      if(rem===3)break;
      const wait=blockedBy[ear];
      if(wait){
        blockedBy[ear]=null;
        for(let i=0;i<wait.length;i++){
          const q=wait[i];
          if(q!==a&&q!==c&&active[q]&&isEar[q]===0&&blocker[q]===ear)classify(q);
        }
      }
      classify(a);classify(c);
    }
    let first=0;while(!active[first])first++;
    const second=next[first],third=next[second];
    if(first<second&&second<third)out.push([loop[first],loop[second],loop[third]]);
    else{
      const remIdx=[first,second,third].sort((x,y)=>x-y);
      out.push([loop[remIdx[0]],loop[remIdx[1]],loop[remIdx[2]]]);
    }
    return out;
  }
  function ensureBVH(){
    if(bvh)return bvh;
    const n=fLen,boxes=new Float64Array(n*6),order=new Uint32Array(n);
    let rMinX=Infinity,rMinY=Infinity,rMinZ=Infinity,rMaxX=-Infinity,rMaxY=-Infinity,rMaxZ=-Infinity;
    for(let f=0;f<n;f++){
      order[f]=f;
      const f3=f*3,a=ix[f3]*3,b=ix[f3+1]*3,c=ix[f3+2]*3,o=f*6;
      const x0=Math.min(p[a],p[b],p[c]),x1=Math.max(p[a],p[b],p[c]);
      const y0=Math.min(p[a+1],p[b+1],p[c+1]),y1=Math.max(p[a+1],p[b+1],p[c+1]);
      const z0=Math.min(p[a+2],p[b+2],p[c+2]),z1=Math.max(p[a+2],p[b+2],p[c+2]);
      boxes[o]=x0;boxes[o+1]=y0;boxes[o+2]=z0;boxes[o+3]=x1;boxes[o+4]=y1;boxes[o+5]=z1;
      if(x0<rMinX)rMinX=x0;if(x1>rMaxX)rMaxX=x1;
      if(y0<rMinY)rMinY=y0;if(y1>rMaxY)rMaxY=y1;
      if(z0<rMinZ)rMinZ=z0;if(z1>rMaxZ)rMaxZ=z1;
    }
    bvh={indexed:n,boxes,order,stack:new Int32Array(128),nodes:[{start:0,end:n,minX:rMinX,minY:rMinY,minZ:rMinZ,maxX:rMaxX,maxY:rMaxY,maxZ:rMaxZ,left:-1,right:-1}]};
    return bvh;
  }
  function splitBVHNode(tree,ni){
    const node=tree.nodes[ni],{boxes,order}=tree,{start,end}=node;
    let cMinX=Infinity,cMinY=Infinity,cMinZ=Infinity,cMaxX=-Infinity,cMaxY=-Infinity,cMaxZ=-Infinity;
    for(let i=start;i<end;i++){
      const o=order[i]*6,cx=boxes[o]+boxes[o+3],cy=boxes[o+1]+boxes[o+4],cz=boxes[o+2]+boxes[o+5];
      if(cx<cMinX)cMinX=cx;if(cx>cMaxX)cMaxX=cx;
      if(cy<cMinY)cMinY=cy;if(cy>cMaxY)cMaxY=cy;
      if(cz<cMinZ)cMinZ=cz;if(cz>cMaxZ)cMaxZ=cz;
    }
    const sx=cMaxX-cMinX,sy=cMaxY-cMinY,sz=cMaxZ-cMinZ;
    const ax=sx>=sy&&sx>=sz?0:sy>=sz?1:2;
    const span=ax===0?sx:ax===1?sy:sz;
    if(!(span>0)){node.left=-2;return false;}
    const mid=ax===0?(cMinX+cMaxX)*.5:ax===1?(cMinY+cMaxY)*.5:(cMinZ+cMaxZ)*.5;
    let l=start,r=end-1;
    while(l<=r){
      const fl=order[l]*6+ax;
      if(boxes[fl]+boxes[fl+3]<mid)l++;
      else{const tmp=order[l];order[l]=order[r];order[r]=tmp;r--;}
    }
    if(l===start||l===end){node.left=-2;return false;}
    const mk=(s,e)=>{
      let x0=Infinity,y0=Infinity,z0=Infinity,x1=-Infinity,y1=-Infinity,z1=-Infinity;
      for(let i=s;i<e;i++){
        const o=order[i]*6;
        if(boxes[o]<x0)x0=boxes[o];if(boxes[o+3]>x1)x1=boxes[o+3];
        if(boxes[o+1]<y0)y0=boxes[o+1];if(boxes[o+4]>y1)y1=boxes[o+4];
        if(boxes[o+2]<z0)z0=boxes[o+2];if(boxes[o+5]>z1)z1=boxes[o+5];
      }
      return {start:s,end:e,minX:x0,minY:y0,minZ:z0,maxX:x1,maxY:y1,maxZ:z1,left:-1,right:-1};
    };
    const li=tree.nodes.length;tree.nodes.push(mk(start,l),mk(l,end));
    node.left=li;node.right=li+1;
    return true;
  }
  function fits(face,other){
    const f0=face[0],f1=face[1],f2=face[2];
    const e1x=f1[0]-f0[0],e1y=f1[1]-f0[1],e1z=f1[2]-f0[2];
    const e2x=f2[0]-f0[0],e2y=f2[1]-f0[1],e2z=f2[2]-f0[2];
    const nx=e1y*e2z-e1z*e2y,ny=e1z*e2x-e1x*e2z,nz=e1x*e2y-e1y*e2x;
    const magnitude=Math.hypot(nx,ny,nz);if(!magnitude)return false;
    const ax0=Math.abs(nx),ax1=Math.abs(ny),ax2=Math.abs(nz);
    const axis=ax0>=ax1&&ax0>=ax2?0:ax1>=ax2?1:2,u=(axis+1)%3,v=(axis+2)%3;
    const min0=Math.min(f0[0],f1[0],f2[0]),max0=Math.max(f0[0],f1[0],f2[0]);
    const min1=Math.min(f0[1],f1[1],f2[1]),max1=Math.max(f0[1],f1[1],f2[1]);
    const min2=Math.min(f0[2],f1[2],f2[2]),max2=Math.max(f0[2],f1[2],f2[2]);
    const copScale=64*Number.EPSILON*magnitude;
    const side=(a,b,c)=>{
      const left=(b[u]-a[u])*(c[v]-a[v]),right=(b[v]-a[v])*(c[u]-a[u]);
      return Math.abs(left-right)<=32*Number.EPSILON*(Math.abs(left)+Math.abs(right))?0:Math.sign(left-right);
    };
    const separated=(tri,against)=>{
      const sign=side(tri[0],tri[1],tri[2]);
      if(!sign)return true;
      for(let k=0;k<3;k++){
        const pk=tri[k],pn=tri[(k+1)%3];
        if(side(pk,pn,against[0])*sign<=0&&side(pk,pn,against[1])*sign<=0&&side(pk,pn,against[2])*sign<=0)return true;
      }
      return false;
    };
    const overlapsPts=(q0,q1,q2)=>{
      for(let k=0;k<3;k++){
        const q=k===0?q0:k===1?q1:q2,dx=q[0]-f0[0],dy=q[1]-f0[1],dz=q[2]-f0[2];
        if(Math.abs(dx*nx+dy*ny+dz*nz)>copScale*Math.hypot(dx,dy,dz))return false;
      }
      const test=[q0,q1,q2];
      return !separated(face,test)&&!separated(test,face);
    };
    const overlapsFace=i3=>{
      const a=ix[i3]*3,b=ix[i3+1]*3,c=ix[i3+2]*3;
      const d0x=p[a]-f0[0],d0y=p[a+1]-f0[1],d0z=p[a+2]-f0[2];
      if(Math.abs(d0x*nx+d0y*ny+d0z*nz)>copScale*Math.hypot(d0x,d0y,d0z))return false;
      const d1x=p[b]-f0[0],d1y=p[b+1]-f0[1],d1z=p[b+2]-f0[2];
      if(Math.abs(d1x*nx+d1y*ny+d1z*nz)>copScale*Math.hypot(d1x,d1y,d1z))return false;
      const d2x=p[c]-f0[0],d2y=p[c+1]-f0[1],d2z=p[c+2]-f0[2];
      if(Math.abs(d2x*nx+d2y*ny+d2z*nz)>copScale*Math.hypot(d2x,d2y,d2z))return false;
      const test=[[p[a],p[a+1],p[a+2]],[p[b],p[b+1],p[b+2]],[p[c],p[c+1],p[c+2]]];
      return !separated(face,test)&&!separated(test,face);
    };
    if(other&&overlapsPts(other[0],other[1],other[2]))return false;
    if(fLen<48){
      for(let f=0;f<fLen;f++){
        const i3=f*3,a=ix[i3]*3,b=ix[i3+1]*3,c=ix[i3+2]*3;
        if(Math.max(p[a],p[b],p[c])>=min0&&Math.min(p[a],p[b],p[c])<=max0&&
           Math.max(p[a+1],p[b+1],p[c+1])>=min1&&Math.min(p[a+1],p[b+1],p[c+1])<=max1&&
           Math.max(p[a+2],p[b+2],p[c+2])>=min2&&Math.min(p[a+2],p[b+2],p[c+2])<=max2&&overlapsFace(i3))return false;
      }
      return true;
    }
    const tree=ensureBVH(),{boxes,order,nodes}=tree;
    let stack=tree.stack,sp=0;stack[sp++]=0;
    while(sp>0){
      const ni=stack[--sp],node=nodes[ni];
      if(node.maxX<min0||node.minX>max0||node.maxY<min1||node.minY>max1||node.maxZ<min2||node.minZ>max2)continue;
      if(node.left===-1&&node.end-node.start>24)splitBVHNode(tree,ni);
      if(node.left>=0){
        if(sp+2>stack.length){const ns=new Int32Array(stack.length*2);ns.set(stack);tree.stack=stack=ns;}
        stack[sp++]=node.right;stack[sp++]=node.left;
      }else{
        for(let i=node.start;i<node.end;i++){
          const f=order[i],o=f*6;
          if(boxes[o+3]>=min0&&boxes[o]<=max0&&boxes[o+4]>=min1&&boxes[o+1]<=max1&&boxes[o+5]>=min2&&boxes[o+2]<=max2&&overlapsFace(f*3))return false;
        }
      }
    }
    for(let f=tree.indexed;f<fLen;f++){
      const i3=f*3,a=ix[i3]*3,b=ix[i3+1]*3,c=ix[i3+2]*3;
      if(Math.max(p[a],p[b],p[c])>=min0&&Math.min(p[a],p[b],p[c])<=max0&&
         Math.max(p[a+1],p[b+1],p[c+1])>=min1&&Math.min(p[a+1],p[b+1],p[c+1])<=max1&&
         Math.max(p[a+2],p[b+2],p[c+2])>=min2&&Math.min(p[a+2],p[b+2],p[c+2])<=max2&&overlapsFace(i3))return false;
    }
    return true;
  }
  function chains(chosen){
    const inc=new Map();
    for(const [i,e]of chosen.entries())for(const v of [e.a,e.b]){
      let list=inc.get(v);if(!list)inc.set(v,list=[]);list.push(i);
    }
    for(const a of inc.values())if(a.length>2)throw Error('Choose unbranched boundary chains');
    const unused=new Set(chosen.map((_,i)=>i)),out=[];
    while(unused.size){
      let first=undefined;
      for(const i of unused){if(inc.get(chosen[i].a).length===1||inc.get(chosen[i].b).length===1){first=i;break;}}
      if(first===undefined)first=unused.values().next().value;
      const e=chosen[first],start=inc.get(e.a).length===1?e.a:inc.get(e.b).length===1?e.b:e.a,ids=[start];
      let cur=start;
      while(true){
        const id=inc.get(cur).find(i=>unused.has(i));
        if(id===undefined)break;
        unused.delete(id);
        const q=chosen[id];
        cur=q.a===cur?q.b:q.a;
        if(cur===start)break;
        ids.push(cur);
      }
      out.push({ids,closed:cur===start});
    }
    return out;
  }
  function bridgePair(chosen){
    if(chosen.length!==2||chosen[0]===chosen[1]||chosen.some(e=>!e||e.count!==1))throw Error('Choose two different boundary edges');
    const [a,b]=chosen,layouts=[[[0,1,2],[0,2,3]],[[0,1,3],[1,2,3]]];
    const dirKey=(u,v)=>v<EDGE_STRIDE?u*EDGE_STRIDE+v:u+':'+v;
    const tryRing=(ring,strictWinding)=>{
      for(const layout of layouts){
        const triangles=layout.map(t=>t.map(i=>ring[i])).filter(t=>t[0]!==t[1]&&t[1]!==t[2]&&t[0]!==t[2]),directed=new Set();
        if(!triangles.length)continue;
        for(const tri of triangles)for(let k=0;k<3;k++)directed.add(dirKey(tri[k],tri[(k+1)%3]));
        if(strictWinding){
          if(chosen.some(e=>!directed.has(dirKey(e.b,e.a))))continue;
          if(triangles.some(t=>t.some((v,i)=>{const w=t[(i+1)%3],edge=edges.get(key(v,w));return edge&&(edge.count>1||edge.a===v);})))continue;
        }else{
          if(!directed.has(dirKey(a.b,a.a))||(!directed.has(dirKey(b.b,b.a))&&!directed.has(dirKey(b.a,b.b))))continue;
          if(triangles.some(t=>t.some((v,i)=>{const w=t[(i+1)%3],edge=edges.get(key(v,w));return edge&&edge.count>1;})))continue;
        }
        const faces=triangles.map(t=>t.map(point));
        if(faces.every((face,i)=>fits(face,faces[i+1])))return triangles;
      }
      return null;
    };
    const distinct=new Set([a.a,a.b,b.a,b.b]).size;
    const coherent=tryRing([a.b,a.a,b.b,b.a],true);
    if(distinct===4){
      const pa=point(a.a),pb=point(a.b),qa=point(b.a),qb=point(b.b);
      const dCoh=length(sub(pa,qb))+length(sub(pb,qa)),dAlt=length(sub(pa,qa))+length(sub(pb,qb));
      if(coherent&&dCoh<=dAlt*1.05)return coherent;
      const alt=tryRing([a.b,a.a,b.a,b.b],false);
      if(alt&&(!coherent||dAlt<dCoh))return alt;
      if(coherent)return coherent;
    }else{
      if(coherent)return coherent;
      const alt=tryRing([a.b,a.a,b.a,b.b],false);
      if(alt)return alt;
    }
    throw Error('Bridge needs two boundary edges with room for a new face');
  }
  function boundaryLoops(chosen){
    const incident=new Map(),visited=new Set(),visitedVertices=new Set(),loops=[];
    for(const edge of chosen)for(const v of [edge.a,edge.b]){let l=incident.get(v);if(!l)incident.set(v,l=[]);l.push(edge);}
    for(const first of chosen){
      if(visited.has(first))continue;
      const queue=[first];visited.add(first);let closed=true;
      for(const edge of queue)for(const v of [edge.a,edge.b]){
        if(visitedVertices.has(v))continue;visitedVertices.add(v);const at=incident.get(v);if(at.length!==2)closed=false;
        for(const next of at)if(!visited.has(next)){visited.add(next);queue.push(next);}
      }
      if(!closed)continue;
      const ids=[];let v=first.a,edge=first;
      do{ids.push(v);v=edge.a===v?edge.b:edge.a;const [a,b]=incident.get(v);edge=a===edge?b:a;}while(v!==ids[0]);
      if(ids.length>=3)loops.push(ids);
    }
    return loops;
  }
  function boundaryAt(loops){
    if(d.edge!==undefined){
      const target=parseEdge(d.edge);
      return target===-1?undefined:loops.find(ids=>ids.some((v,i)=>key(v,ids[(i+1)%ids.length])===target));
    }
    if(d.vertex!==undefined)return loops.find(ids=>ids.includes(d.vertex));
    return loops.length===1?loops[0]:null;
  }
  function holeCap(loop){
    const first=edges.get(key(loop[0],loop[1]));if(first.a===loop[0])loop=loop.slice().reverse();
    const cap=triangulate(loop);
    if(cap.some(tri=>!fits([point(tri[0]),point(tri[1]),point(tri[2])],null)))throw Error('Boundary is already covered');
    return cap;
  }
  const getBoundaryEdges=()=>edges._typed?edges.boundaryEdges():[...edges.values()].filter(e=>e.count===1);
  if(d.op==='boundary'||d.op==='availability'){
    const boundary=getBoundaryEdges(),loops=boundaryLoops(boundary);
    if(d.op==='availability')return {closeHole:loops.length>0,bridge:boundary.length>=2};
    const ids=boundaryAt(loops);
    if(ids)try{holeCap(ids);return {vertices:ids,edges:ids.map((v,i)=>fmtEdge(v,ids[(i+1)%ids.length])),closed:true};}catch{}
    return {vertices:[],edges:[]};
  }
  if(d.op==='loop'){
    const e=edges.get(parseEdge(d.edge));
    if(!e)throw Error('Choose a mesh edge');
    const ref=length(sub(point(e.b),point(e.a))),cosLim=-Math.cos(Math.PI/8),
      walk=(start,next)=>{
        const out=[start],seen=new Set([start]);
        let prev=start,cur=next;
        while(!seen.has(cur)){
          out.push(cur);seen.add(cur);
          const pCur=point(cur),dir=sub(point(prev),pCur),len=length(dir);
          let bestN=-1,bestCost=Infinity;
          const visitNb=n=>{
            if(n===prev)return;
            const v=sub(point(n),pCur),l=length(v),cos=dot(dir,v)/(len*l||1);
            if(cos>cosLim)return;
            const cost=cos+1+.35*Math.abs(Math.log((l||1)/(ref||1)));
            if(cost<bestCost||(cost===bestCost&&n<bestN)){bestCost=cost;bestN=n;}
          };
          if(adj.off){for(let i=adj.off[cur],end=adj.off[cur+1];i<end;i++)visitNb(adj.data[i]);}
          else{for(const n of adj[cur])visitNb(n);}
          if(bestN<0)break;
          prev=cur;cur=bestN;
        }
        return {out,closed:cur===start};
      },forward=walk(e.a,e.b);
    let ids=forward.out;
    if(!forward.closed){
      const backward=walk(e.b,e.a);
      ids=[...backward.out.slice(2).reverse(),...ids];
    }
    return {
      vertices:ids,
      edges:ids.slice(1).map((b,i)=>fmtEdge(ids[i],b)).concat(forward.closed?[fmtEdge(ids.at(-1),ids[0])]:[]),
      closed:forward.closed
    };
  }
  if(d.op==='bridge'||d.op==='closeHole'){
    const allBoundary=getBoundaryEdges();
    const chosen=d.op==='closeHole'?allBoundary:(d.edges?.length?d.edges.map(raw=>{const e=edges.get(parseEdge(raw));if(!e||e.count!==1)throw Error('Choose boundary edges');return e;}):allBoundary);
    if(d.op==='bridge'&&chosen.length===2){const src=chosen[0].f0??-1;for(const tri of bridgePair(chosen))append(tri,src);}
    else if(d.op==='closeHole'){
      const loops=boundaryLoops(chosen);let targets=[];
      if(d.edge!==undefined||d.vertex!==undefined){const one=boundaryAt(loops);if(one)targets=[one];}
      else if(d.selectedEdges?.length){const set=new Set(d.selectedEdges.map(parseEdge));targets=loops.filter(ids=>ids.some((v,i)=>set.has(key(v,ids[(i+1)%ids.length]))));}
      else if(d.selectedVertices?.length){const set=new Set(d.selectedVertices);targets=loops.filter(ids=>ids.some(v=>set.has(v)));}
      else if(d.selectedFaces?.length){const set=new Set(d.selectedFaces);targets=loops.filter(ids=>ids.some((v,i)=>{const e=edges.get(key(v,ids[(i+1)%ids.length]));return e&&set.has(e.f0);}));}
      else if(loops.length===1)targets=[loops[0]];
      const preferredFaces=d.selectedFaces?.length?new Set(d.selectedFaces):null;
      let closedAny=false;
      const defaultEdgeKey=d.edge!==undefined?parseEdge(d.edge):-1;
      for(const loop of targets){
        let cap;
        try{cap=holeCap(loop);}
        catch(error){if(d.interactive)continue;throw error;}
        const edgeFace=new Map(),vertUV=hasUV?new Map():null;
        let defaultSource=-1;
        if(defaultEdgeKey!==-1){const de=edges.get(defaultEdgeKey);if(de)defaultSource=de.f0??-1;}
        for(let i=0;i<loop.length;i++){
          const u=loop[i],v=loop[(i+1)%loop.length],id=key(u,v),e=edges.get(id),f=e?.f0??-1;
          if(f>=0){edgeFace.set(id,f);if(defaultSource<0||(preferredFaces?.has(f)&&!preferredFaces.has(defaultSource)))defaultSource=f;}
          if(vertUV&&f>=0){for(let k=0;k<3;k++){const vv=ix[f*3+k];if(!vertUV.has(vv))vertUV.set(vv,[uv[f*6+k*2],uv[f*6+k*2+1]]);}}
        }
        for(const tri of cap){
          let src=defaultSource;
          for(let k=0;k<3;k++){const f=edgeFace.get(key(tri[k],tri[(k+1)%3]));if(f!==undefined){if(!preferredFaces||preferredFaces.has(f)||src<0)src=f;if(preferredFaces?.has(f))break;}}
          const cornerUV=vertUV?tri.flatMap(v=>vertUV.get(v)||[0,0]):null;
          append(tri,src,cornerUV);
        }
        closedAny=true;
      }
      if(!closedAny){if(d.interactive)return {vertexCount:vLen,triangleCount:fLen};throw Error('Choose one closed boundary');}
    }else{
      const parts=chains(chosen);
      const bSet=new Set(parts[1]?.ids||[]);
      if(parts.length!==2||parts[0].closed!==parts[1].closed||parts[0].ids.length!==parts[1].ids.length||parts[0].ids.some(v=>bSet.has(v)))
        throw Error('Bridge needs two separate boundary chains with equal vertex counts');
      let A=parts[0].ids,B=parts[1].ids,n=A.length;
      const ea=edges.get(key(A[0],A[1]));
      if(ea.a===A[0])A=A.slice().reverse();
      let best=null,score=Infinity;
      for(const strict of [true,false]){
        for(const q of [B,B.slice().reverse()])
          for(let shift=0;shift<(parts[0].closed?n:1);shift++){
            const c0=q[shift%n],c1=q[(1+shift)%n],edge=edges.get(key(c0,c1));
            if(strict&&edge.a!==c0)continue;
            let cost=0;
            for(let i=0;i<n;i++){
              const a3=A[i]*3,b3=q[(i+shift)%n]*3,dx=p[a3]-p[b3],dy=p[a3+1]-p[b3+1],dz=p[a3+2]-p[b3+2];
              cost+=dx*dx+dy*dy+dz*dz;
            }
            if(cost<score){score=cost;best=q.map((_,i)=>q[(i+shift)%n]);}
          }
        if(best)break;
      }
      if(!best)throw Error('Boundary directions do not form an oriented bridge');
      B=best;
      const src=chosen[0].f0??-1;
      for(let i=0;i<(parts[0].closed?n:n-1);i++){
        const j=(i+1)%n;
        append([A[i],A[j],B[j]],src);
        append([A[i],B[j],B[i]],src);
      }
    }
  }else if(d.op==='lineCut'){
    if(!d.screen||d.screen.length!==vLen*3||!d.line||d.line.length<2)
      throw Error('Line Cut needs projected vertices and a line');
    let sLen=vLen*3,screen=new Float64Array(Math.max(12,sLen+48));
    screen.set(d.screen,0);
    const pushScreen=(x,y,w)=>{
      if(sLen+3>screen.length){const ns=new Float64Array(Math.max(sLen+3,screen.length*2));ns.set(screen);screen=ns;}
      screen[sLen]=x;screen[sLen+1]=y;screen[sLen+2]=w;sLen+=3;
    };
    const cutFaces=d.cutFaces?.length?new Set(d.cutFaces):null,
      cutEdges=d.cutEdges?.length?new Set(d.cutEdges.map(parseEdge)):null;
    const turn=(a,b,c)=>(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]),
      work=d.line.slice(1).map((T,i)=>({S:d.line[i],T,ranges:d.visibleLines?new Map():null}));
    for(const run of d.visibleLines||[]){
      const rf3=run.face*3,v0=d.indices[rf3]*3,v1=d.indices[rf3+1]*3,v2=d.indices[rf3+2]*3;
      const P0=[screen[v0],screen[v0+1]],P1=[screen[v1],screen[v1+1]],P2=[screen[v2],screen[v2+1]],D=turn(P0,P1,P2);
      if(Math.abs(D)<1e-12)continue;
      const weights=pt=>{const b=turn(P0,pt,P2)/D,c=turn(P0,P1,pt)/D;return [1-b-c,b,c];};
      const a=weights(run.a),b=weights(run.b);
      let lo=0,hi=1;
      for(let k=0;k<3;k++){
        const delta=b[k]-a[k];
        if(Math.abs(delta)<1e-14){if(a[k]<-1e-10)hi=-1;continue;}
        const t=-a[k]/delta;
        if(delta>0)lo=Math.max(lo,t);else hi=Math.min(hi,t);
      }
      if(lo>hi)continue;
      const start=Math.abs(run.start-lo)<=run.step*2?lo:Math.max(lo,run.start),
        end=Math.abs(run.end-hi)<=run.step*2?hi:Math.min(hi,run.end),
        ranges=work[run.segment-1]?.ranges;
      if(end-start<=1e-10||!ranges)continue;
      if(!ranges.has(run.face))ranges.set(run.face,[]);
      ranges.get(run.face).push([start,end]);
    }
    for(const {S,T,ranges}of work){
      if(ranges&&!ranges.size)continue;
      const cuts=new Map(),screenPoint=v=>[screen[v*3],screen[v*3+1]],dx=T[0]-S[0],dy=T[1]-S[1],l2=dx*dx+dy*dy;
      if(l2<1e-20)continue;
      const segLine=[S,T],endpointEps=1e-3/Math.sqrt(l2),
        parameter=pt=>((pt[0]-S[0])*dx+(pt[1]-S[1])*dy)/l2,
        visible=(source,t)=>(!cutFaces||cutFaces.has(source))&&(!ranges||ranges.get(source)?.some(([a,b])=>t>=a-endpointEps&&t<=b+endpointEps));
      // Subdivide each source face once for all visibility interval endpoints.
      let oldFLen=fLen,before=ix,oldSources=sources,oldUV=uv;
      ix=new Uint32Array(Math.max(12,(oldFLen+16)*3));sources=new Int32Array(Math.max(4,oldFLen+16));if(hasUV)uv=new Float64Array(Math.max(24,(oldFLen+16)*6));
      fLen=0;ixLen=0;
      for(let f=0;f<oldFLen;f++){
        const f3=f*3;
        if(!cutCandidate(before,f3,screen,segLine)){
          ensureFaceCapacity(fLen+1);
          const fi=fLen++,i3=fi*3;ixLen=fLen*3;
          ix[i3]=before[f3];ix[i3+1]=before[f3+1];ix[i3+2]=before[f3+2];
          sources[fi]=oldSources[f];
          if(hasUV){const f6=f*6,i6=fi*6;for(let k=0;k<6;k++)uv[i6+k]=oldUV[f6+k];}
          continue;
        }
        const source=oldSources[f],intervals=ranges?ranges.get(source):[[0,1]],
          endpoints=!cutEdges&&(!cutFaces||cutFaces.has(source))&&intervals?[...new Set(intervals.flat())]:[],
          cells=[{tri:[before[f3],before[f3+1],before[f3+2]],U:hasUV?[oldUV[f*6],oldUV[f*6+1],oldUV[f*6+2],oldUV[f*6+3],oldUV[f*6+4],oldUV[f*6+5]]:null}];
        for(const t of endpoints){
          const endpoint=[S[0]+dx*t,S[1]+dy*t];
          for(let j=0;j<cells.length;j++){
            const {tri,U}=cells[j],P=[screenPoint(tri[0]),screenPoint(tri[1]),screenPoint(tri[2])],den=turn(P[0],P[1],P[2]);
            if(Math.abs(den)<1e-12||screen[tri[0]*3+2]<=0||screen[tri[1]*3+2]<=0||screen[tri[2]*3+2]<=0)continue;
            const b=turn(P[0],endpoint,P[2])/den,c=turn(P[0],P[1],endpoint)/den,a=1-b-c;
            if(Math.min(a,b,c)<=1e-7)continue;
            let q0=a/screen[tri[0]*3+2],q1=b/screen[tri[1]*3+2],q2=c/screen[tri[2]*3+2];
            const sum=q0+q1+q2;q0/=sum;q1/=sum;q2/=sum;
            const t0=tri[0]*3,t1=tri[1]*3,t2=tri[2]*3;
            const vertex=addCoord(q0*p[t0]+q1*p[t1]+q2*p[t2],q0*p[t0+1]+q1*p[t1+1]+q2*p[t2+1],q0*p[t0+2]+q1*p[t1+2]+q2*p[t2+2]);
            const u=U&&[q0*U[0]+q1*U[2]+q2*U[4],q0*U[1]+q1*U[3]+q2*U[5]];
            pushScreen(endpoint[0],endpoint[1],1/sum);
            cells.splice(j,1,
              ...tri.map((v,k)=>({
                tri:[v,tri[(k+1)%3],vertex],
                U:U&&[U[k*2],U[k*2+1],U[((k+1)%3)*2],U[((k+1)%3)*2+1],u[0],u[1]]
              }))
            );
            break;
          }
        }
        for(const {tri,U}of cells)append(tri,source,U);
      }
      const next=topology(segLine,screen);
      for(const [id,e]of next.edges){
        if(cutEdges&&!cutEdges.has(id))continue;
        const a=screenPoint(e.a),b=screenPoint(e.b),ex=b[0]-a[0],ey=b[1]-a[1],den=dx*ey-dy*ex;
        const wa=screen[e.a*3+2],wb=screen[e.b*3+2];if(wa<=0||wb<=0)continue;
        const parameters=[];
        if(Math.abs(den)>1e-12){
          const x=a[0]-S[0],y=a[1]-S[1],t=(x*ey-y*ex)/den;
          if(t>=-endpointEps&&t<=1+endpointEps&&e.faces.some(f=>visible(sources[f],t)))parameters.push((x*dy-y*dx)/den);
        }else if(Math.abs(turn(S,T,a))<1e-7){
          const ta=parameter(a),tb=parameter(b);
          if(Math.abs(tb-ta)>1e-12)for(const face of e.faces){
            const source=sources[face];if(cutFaces&&!cutFaces.has(source))continue;
            for(const interval of ranges?ranges.get(source)||[]:[[0,1]])for(const t of interval)parameters.push((t-ta)/(tb-ta));
          }
        }
        const splits=[];let previous=-1;
        for(const u of parameters.sort((x,y)=>x-y)){
          if(u<=1e-7||u>=1-1e-7||u-previous<1e-7)continue;
          previous=u;
          const local=u*wa/((1-u)*wb+u*wa),ea3=e.a*3,eb3=e.b*3;
          const v=addCoord(p[ea3]+(p[eb3]-p[ea3])*local,p[ea3+1]+(p[eb3+1]-p[ea3+1])*local,p[ea3+2]+(p[eb3+2]-p[ea3+2])*local);
          pushScreen(a[0]+ex*u,a[1]+ey*u,wa+(wb-wa)*local);
          splits.push({v,t:local});
        }
        if(splits.length){
          cuts.set(id,{a:e.a,splits});
          if(cutEdges){cutEdges.delete(id);let last=e.a;for(const {v}of splits){cutEdges.add(key(last,v));last=v;}cutEdges.add(key(last,e.b));}
        }
      }
      if(!cuts.size)continue;
      const splitFLen=fLen,split=ix,splitSources=sources,splitUV=uv;
      ix=new Uint32Array(Math.max(12,(splitFLen+cuts.size*2)*3));sources=new Int32Array(Math.max(4,splitFLen+cuts.size*2));
      if(hasUV)uv=new Float64Array(Math.max(24,(splitFLen+cuts.size*2)*6));
      fLen=0;ixLen=0;
      for(let f=0;f<splitFLen;f++){
        const f3=f*3;
        if(!cutCandidate(split,f3,screen,segLine)){
          ensureFaceCapacity(fLen+1);
          const fi=fLen++,i3=fi*3;ixLen=fLen*3;
          ix[i3]=split[f3];ix[i3+1]=split[f3+1];ix[i3+2]=split[f3+2];
          sources[fi]=splitSources[f];
          if(hasUV){const f6=f*6,i6=fi*6;for(let k=0;k<6;k++)uv[i6+k]=splitUV[f6+k];}
          continue;
        }
        const tri=[split[f3],split[f3+1],split[f3+2]],source=splitSources[f];
        const U=hasUV?[splitUV[f*6],splitUV[f*6+1],splitUV[f*6+2],splitUV[f*6+3],splitUV[f*6+4],splitUV[f*6+5]]:null;
        const c0=cuts.get(key(tri[0],tri[1])),c1=cuts.get(key(tri[1],tri[2])),c2=cuts.get(key(tri[2],tri[0]));
        if(!c0&&!c1&&!c2){append(tri,source,U);continue;}
        const incident=[c0,c1,c2],poly=[],corner=U?new Map():null,marks=[];let alongSide=false;
        for(let i=0;i<3;i++){
          const v=tri[i],j=(i+1)%3,on=Math.abs(turn(S,T,screenPoint(v)))<1e-7;
          poly.push(v);if(U)corner.set(v,[U[i*2],U[i*2+1]]);
          if(on){marks.push(v);alongSide||=Math.abs(turn(S,T,screenPoint(tri[j])))<1e-7;}
          const edge=incident[i];if(!edge)continue;
          const forward=edge.a===v,list=forward?edge.splits:edge.splits.slice().reverse();
          for(const cut of list){
            poly.push(cut.v);marks.push(cut.v);const t=forward?cut.t:1-cut.t;
            if(U)corner.set(cut.v,[U[i*2]*(1-t)+U[j*2]*t,U[i*2+1]*(1-t)+U[j*2+1]*t]);
          }
        }
        let polys=[poly];
        if(!alongSide&&marks.length===2&&visible(source,(parameter(screenPoint(marks[0]))+parameter(screenPoint(marks[1])))/2)){
          const a=poly.indexOf(marks[0]),b=poly.indexOf(marks[1]),lo=Math.min(a,b),hi=Math.max(a,b);
          polys=[poly.slice(lo,hi+1),poly.slice(hi).concat(poly.slice(0,lo+1))].filter(loop=>loop.length>=3);
        }
        for(const rawLoop of polys){
          const loop=[];for(const v of rawLoop)if(!loop.length||loop.at(-1)!==v)loop.push(v);
          while(loop.length>1&&loop.at(-1)===loop[0])loop.pop();
          if(loop.length<3)continue;
          let faces;if(loop.length===3)faces=[loop];
          else{try{faces=triangulate(loop);}catch{faces=[];for(let k=1;k+1<loop.length;k++)faces.push([loop[0],loop[k],loop[k+1]]);}}
          for(const face of faces)append(face,source,U&&face.flatMap(v=>corner.get(v)));
        }
      }
    }
    d.screen=screen.subarray(0,sLen);
  }else throw Error('Unknown polygon operation');
  const outVerts=new Float32Array(vLen*3);for(let i=0,n=vLen*3;i<n;i++)outVerts[i]=p[i];
  const outUV=hasUV?new Float32Array(fLen*6):null;if(hasUV)for(let i=0,n=fLen*6;i<n;i++)outUV[i]=uv[i];
  return {
    vertices:outVerts,
    indices:ix.length===ixLen?ix:ix.slice(0,ixLen),
    uv:outUV,
    sourceFaces:sources.length===fLen?sources:sources.slice(0,fLen),
    vertexCount:vLen,
    triangleCount:fLen,
    nativeExact:true,
    createdVertex:d.createdVertex
  };
}

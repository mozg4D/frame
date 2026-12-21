// Verbatim frozen JS reference oracle extracted from index.html (commit b5a9056)
// before moving ConstructedSurface, Extrude, Lathe, Sweep, planarExtrusion,
// orderedExtrusion, and directExtrusions into shared C++23.
// Used solely by tests to verify parity of the C++23 module.

function frameCubicNumber(a,b,c,d,t){const s=1-t;return s*s*s*a+3*s*s*t*b+3*s*t*t*c+t*t*t*d;}
function FrameSplineKernel(e){function frameValueKey(input){
  // Collision-free structural cache keys; no document serialization or numeric rounding.
  const parts=[],active=new Set();
  function visit(v, depth) {
    if (depth > 128) throw Error('Value key depth limit');
    if (v === null) {
      parts.push('z');
      return;
    }
    const type = typeof v;
    if (type === 'undefined') {
      parts.push('u');
      return;
    }
    if (type === 'boolean') {
      parts.push(v ? 't' : 'f');
      return;
    }
    if (type === 'number') {
      parts.push('n', Object.is(v, -0) ? '-0' : String(v), ';');
      return;
    }
    if (type === 'string') {
      parts.push('s', String(v.length), ':', v);
      return;
    }
    if (type !== 'object' || active.has(v))
      throw Error('Invalid value key');
    active.add(v);
    if (ArrayBuffer.isView(v)) {
      parts.push('v', v.constructor.name, ':', String(v.length), ':');
      for (const x of v) visit(x, depth + 1);
    } else if (Array.isArray(v)) {
      parts.push('a', String(v.length), ':');
      for (const x of v) visit(x, depth + 1);
    } else {
      const keys = Object.keys(v).filter(k => typeof v[k] !== 'function' && typeof v[k] !== 'symbol');
      parts.push('o', String(keys.length), ':');
      for (const k of keys) {
        visit(k, depth + 1);
        visit(v[k], depth + 1);
      }
    }
    active.delete(v);
  }
  visit(input,0);return parts.join('');
}
const t={};!function(e){"use strict";
const t=(()=>{
  const add=(a,b)=>[a[0]+b[0],a[1]+b[1],a[2]+b[2]];
  const sub=(a,b)=>[a[0]-b[0],a[1]-b[1],a[2]-b[2]];
  const mul=(a,s)=>[a[0]*s,a[1]*s,a[2]*s];
  const dot=(a,b)=>a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
  const cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]];
  const len=a=>Math.hypot(a[0],a[1],a[2]);
  const unit=a=>{const l=len(a);return l>1e-30?mul(a,1/l):[0,0,0];};
  const mix=(a,b,t)=>[a[0]+(b[0]-a[0])*t,a[1]+(b[1]-a[1])*t,a[2]+(b[2]-a[2])*t];
  const clamp=(x,lo,hi)=>Math.max(lo,Math.min(hi,x));
  const c01=x=>x<=0?0:x>=1?1:x;
  const perp=(v,u)=>sub(v,mul(u,dot(v,u)));
  const s5=x=>x<=0?0:x>=1?1:x*x*x*(x*(6*x-15)+10);
  function cloneEdge(e,off){
    const shift=p=>[p[0]-(off?.[0]||0),p[1]-(off?.[1]||0),p[2]-(off?.[2]||0)];
    const r=e.map(shift);
    if(e.pieces){r.pieces=e.pieces.map(pc=>pc.map(shift));r.knots=e.knots.slice();}
    return r;
  }
  function bezInto(c,t,out,off=0){
    if(c.pieces){
      const k=c.knots;let lo=0,hi=k.length-1;t=c01(t);
      while(hi-lo>1){const m=lo+hi>>1;k[m]<=t?lo=m:hi=m;}
      const dt=k[lo+1]-k[lo];return bezInto(c.pieces[lo],(t-k[lo])/(dt||1),out,off);
    }
    const u=1-t,u2=u*u,t2=t*t,b0=u2*u,b1=3*u2*t,b2=3*u*t2,b3=t2*t;
    const p0=c[0],p1=c[1],p2=c[2],p3=c[3];
    out[off]=b0*p0[0]+b1*p1[0]+b2*p2[0]+b3*p3[0];
    out[off+1]=b0*p0[1]+b1*p1[1]+b2*p2[1]+b3*p3[1];
    out[off+2]=b0*p0[2]+b1*p1[2]+b2*p2[2]+b3*p3[2];
    return out;
  }
  function derivInto(c,t,out,off=0){
    if(c.pieces){
      const k=c.knots;let lo=0,hi=k.length-1;t=c01(t);
      while(hi-lo>1){const m=lo+hi>>1;k[m]<=t?lo=m:hi=m;}
      const dt=k[lo+1]-k[lo],inv=1/(dt||1);
      derivInto(c.pieces[lo],(t-k[lo])*inv,out,off);
      out[off]*=inv;out[off+1]*=inv;out[off+2]*=inv;return out;
    }
    const u=1-t,b0=3*u*u,b1=6*u*t,b2=3*t*t;
    const p0=c[0],p1=c[1],p2=c[2],p3=c[3];
    out[off]=b0*(p1[0]-p0[0])+b1*(p2[0]-p1[0])+b2*(p3[0]-p2[0]);
    out[off+1]=b0*(p1[1]-p0[1])+b1*(p2[1]-p1[1])+b2*(p3[1]-p2[1]);
    out[off+2]=b0*(p1[2]-p0[2])+b1*(p2[2]-p1[2])+b2*(p3[2]-p2[2]);
    return out;
  }
  function tangentInto(c,t,out,off=0){
    derivInto(c,t,out,off);
    const d0=out[off],d1=out[off+1],d2=out[off+2];
    if(d0*d0+d1*d1+d2*d2>1e-24)return out;
    if(c.pieces){
      const k=c.knots;let lo=0,hi=k.length-1;t=c01(t);
      while(hi-lo>1){const m=lo+hi>>1;k[m]<=t?lo=m:hi=m;}
      const dt=k[lo+1]-k[lo];return tangentInto(c.pieces[lo],(t-k[lo])/(dt||1),out,off);
    }
    if(t<=1e-12){
      for(let i=1;i<4;i++){
        const dx=c[i][0]-c[0][0],dy=c[i][1]-c[0][1],dz=c[i][2]-c[0][2];
        if(dx*dx+dy*dy+dz*dz>1e-24){out[off]=dx;out[off+1]=dy;out[off+2]=dz;return out;}
      }
    }else if(t>=1-1e-12){
      for(let i=2;i>=0;i--){
        const dx=c[3][0]-c[i][0],dy=c[3][1]-c[i][1],dz=c[3][2]-c[i][2];
        if(dx*dx+dy*dy+dz*dz>1e-24){out[off]=dx;out[off+1]=dy;out[off+2]=dz;return out;}
      }
    }else{
      const p0=c[0],p1=c[1],p2=c[2],p3=c[3],u=1-t;
      const dx=6*(u*(p2[0]-2*p1[0]+p0[0])+t*(p3[0]-2*p2[0]+p1[0]));
      const dy=6*(u*(p2[1]-2*p1[1]+p0[1])+t*(p3[1]-2*p2[1]+p1[1]));
      const dz=6*(u*(p2[2]-2*p1[2]+p0[2])+t*(p3[2]-2*p2[2]+p1[2]));
      if(dx*dx+dy*dy+dz*dz>1e-24){out[off]=dx;out[off+1]=dy;out[off+2]=dz;return out;}
    }
    out[off]=c[3][0]-c[0][0];out[off+1]=c[3][1]-c[0][1];out[off+2]=c[3][2]-c[0][2];
    return out;
  }
  function bez(c,t){const o=[0,0,0];bezInto(c,t,o,0);return o;}
  function deriv(c,t){const o=[0,0,0];derivInto(c,t,o,0);return o;}
  function tangentVector(c,t){const o=[0,0,0];tangentInto(c,t,o,0);return o;}
  function rotation(a,b){
    a=unit(a);b=unit(b);const d=dot(a,b);
    if(d<-0.999999){const ref=Math.abs(a[0])<0.8?[1,0,0]:[0,1,0];return [...unit(cross(a,ref)),0];}
    return unit([...cross(a,b),1+d]);
  }
  function rotate(q,v){const t=mul(cross(q,v),2);return add(v,add(mul(t,q[3]),cross(q,t)));}
  function angular(a,b,t,fallback){
    a=unit(a);b=unit(b);const dp=clamp(dot(a,b),-1,1);
    if(dp>0.9999999)return unit(mix(a,b,t));
    if(dp<-0.999999){
      let ax=fallback?perp(fallback,a):[0,0,0];
      if(len(ax)<1e-9)ax=cross(a,Math.abs(a[0])<0.8?[1,0,0]:[0,1,0]);
      ax=unit(ax);return add(mul(a,Math.cos(Math.PI*t)),mul(ax,Math.sin(Math.PI*t)));
    }
    const ang=Math.acos(dp),sn=Math.sin(ang);
    return add(mul(a,Math.sin((1-t)*ang)/sn),mul(b,Math.sin(t*ang)/sn));
  }
  function normalizeEdge(c){
    if(c.pieces){const r=c.map(p=>p.slice());r.pieces=c.pieces.map(normalizeEdge);r.knots=c.knots.slice();return r;}
    const h0=len(sub(c[1],c[0])),h1=len(sub(c[3],c[2])),ch=len(sub(c[3],c[0]));
    if(ch>1e-12&&h0<=1e-12*ch&&h1<=1e-12*ch)return [c[0].slice(),mix(c[0],c[3],1/3),mix(c[0],c[3],2/3),c[3].slice()];
    return c.map(p=>p.slice());
  }
  function reverseEdge(c){
    const r=c.slice().reverse();
    if(c.pieces){r.pieces=c.pieces.slice().reverse().map(pc=>pc.slice().reverse());r.knots=c.knots.slice().reverse().map(k=>1-k);}
    return r;
  }
  function isCanonicalOrder(c){
    for(let k=0;k<3;k++)if(c[0][k]!==c[3][k])return c[0][k]<c[3][k];
    for(let k=0;k<3;k++)if(c[1][k]!==c[2][k])return c[1][k]<c[2][k];
    return true;
  }
  function slerpPrep(aIn,bIn,fallback){
    const a=unit(aIn),b=unit(bIn),dp=clamp(dot(a,b),-1,1);
    if(dp>0.9999999)return {mode:0,ax:a[0],ay:a[1],az:a[2],bx:b[0],by:b[1],bz:b[2],ang:0,invSin:0,fx:0,fy:0,fz:0};
    if(dp<-0.999999){
      let ax=fallback?perp(fallback,a):[0,0,0];
      if(len(ax)<1e-9)ax=cross(a,Math.abs(a[0])<0.8?[1,0,0]:[0,1,0]);
      ax=unit(ax);
      return {mode:2,ax:a[0],ay:a[1],az:a[2],bx:b[0],by:b[1],bz:b[2],ang:Math.PI,invSin:0,fx:ax[0],fy:ax[1],fz:ax[2]};
    }
    const ang=Math.acos(dp);
    return {mode:1,ax:a[0],ay:a[1],az:a[2],bx:b[0],by:b[1],bz:b[2],ang,invSin:1/Math.sin(ang),fx:0,fy:0,fz:0};
  }
  function slerpInto(p,t,out,off){
    if(p.mode===1){
      const w0=Math.sin((1-t)*p.ang)*p.invSin,w1=Math.sin(t*p.ang)*p.invSin;
      out[off]=p.ax*w0+p.bx*w1;out[off+1]=p.ay*w0+p.by*w1;out[off+2]=p.az*w0+p.bz*w1;return;
    }
    if(p.mode===0){
      const x=p.ax+(p.bx-p.ax)*t,y=p.ay+(p.by-p.ay)*t,z=p.az+(p.bz-p.az)*t,l=Math.sqrt(x*x+y*y+z*z);
      if(l>1e-30){const inv=1/l;out[off]=x*inv;out[off+1]=y*inv;out[off+2]=z*inv;}else{out[off]=out[off+1]=out[off+2]=0;}
      return;
    }
    const c=Math.cos(Math.PI*t),s=Math.sin(Math.PI*t);
    out[off]=p.ax*c+p.fx*s;out[off+1]=p.ay*c+p.fy*s;out[off+2]=p.az*c+p.fz*s;
  }
  function angularScalar(ax,ay,az,bx,by,bz,t,out,off){
    const la=Math.sqrt(ax*ax+ay*ay+az*az),lb=Math.sqrt(bx*bx+by*by+bz*bz);
    if(la>1e-30){ax/=la;ay/=la;az/=la;}if(lb>1e-30){bx/=lb;by/=lb;bz/=lb;}
    const dp=clamp(ax*bx+ay*by+az*bz,-1,1);
    if(dp>0.9999999){
      const x=ax+(bx-ax)*t,y=ay+(by-ay)*t,z=az+(bz-az)*t,l=Math.sqrt(x*x+y*y+z*z)||1;
      out[off]=x/l;out[off+1]=y/l;out[off+2]=z/l;return;
    }
    if(dp<-0.999999){
      let fx,fy,fz;
      if(Math.abs(ax)<0.8){fx=0;fy=az;fz=-ay;}else{fx=-az;fy=0;fz=ax;}
      const fl=Math.sqrt(fx*fx+fy*fy+fz*fz)||1;fx/=fl;fy/=fl;fz/=fl;
      const c=Math.cos(Math.PI*t),s=Math.sin(Math.PI*t);
      out[off]=ax*c+fx*s;out[off+1]=ay*c+fy*s;out[off+2]=az*c+fz*s;return;
    }
    const ang=Math.acos(dp),inv=1/Math.sin(ang),w0=Math.sin((1-t)*ang)*inv,w1=Math.sin(t*ang)*inv;
    out[off]=ax*w0+bx*w1;out[off+1]=ay*w0+by*w1;out[off+2]=az*w0+bz*w1;
  }
  function idealSpeedScalar(cx,cy,cz,dx,dy,dz){
    const L=Math.sqrt(cx*cx+cy*cy+cz*cz);if(L<1e-15)return 0;
    let dp=(dx*cx+dy*cy+dz*cz)/L;if(dp<0)dp=0;else if(dp>1)dp=1;
    return (2*L)/(1+dp);
  }
  function hermiteRib(rib,s,out){
    const s2=s*s,s3=s2*s,h00=2*s3-3*s2+1,h10=s3-2*s2+s,h01=-2*s3+3*s2,h11=s3-s2;
    out[0]=h00*rib[0]+h10*rib[6]+h01*rib[3]+h11*rib[9];
    out[1]=h00*rib[1]+h10*rib[7]+h01*rib[4]+h11*rib[10];
    out[2]=h00*rib[2]+h10*rib[8]+h01*rib[5]+h11*rib[11];
  }
  function buildEdgeRMF(rawCurve,N=64){
    const flipped=!isCanonicalOrder(rawCurve),c=flipped?reverseEdge(rawCurve):rawCurve;
    const pts=new Float64Array(3*(N+1)),T=new Float64Array(3*(N+1)),R=new Float64Array(3*(N+1)),cum=new Float64Array(N+1);
    for(let i=0;i<=N;i++){
      const u=i/N,o=3*i;
      bezInto(c,u,pts,o);tangentInto(c,u,T,o);
      const tl=Math.sqrt(T[o]*T[o]+T[o+1]*T[o+1]+T[o+2]*T[o+2]);
      if(tl>1e-30){const inv=1/tl;T[o]*=inv;T[o+1]*=inv;T[o+2]*=inv;}else{T[o]=T[o+1]=T[o+2]=0;}
      if(i>0){const dx=pts[o]-pts[o-3],dy=pts[o+1]-pts[o-2],dz=pts[o+2]-pts[o-1];cum[i]=cum[i-1]+Math.sqrt(dx*dx+dy*dy+dz*dz);}
    }
    const totalLen=cum[N]||1,invTotal=1/totalLen;
    for(let i=0;i<=N;i++)cum[i]*=invTotal;
    const t0x=T[0],t0y=T[1],t0z=T[2];
    let r0x,r0y,r0z;
    if(Math.abs(t0x)<0.8){r0x=1-t0x*t0x;r0y=-t0y*t0x;r0z=-t0z*t0x;}
    else{r0x=-t0x*t0y;r0y=1-t0y*t0y;r0z=-t0z*t0y;}
    const r0l=Math.sqrt(r0x*r0x+r0y*r0y+r0z*r0z)||1;R[0]=r0x/r0l;R[1]=r0y/r0l;R[2]=r0z/r0l;
    for(let i=0;i<N;i++){
      const o=3*i,n=o+3;
      const v1x=pts[n]-pts[o],v1y=pts[n+1]-pts[o+1],v1z=pts[n+2]-pts[o+2];
      const c1=v1x*v1x+v1y*v1y+v1z*v1z;
      let rLx=R[o],rLy=R[o+1],rLz=R[o+2],tLx=T[o],tLy=T[o+1],tLz=T[o+2];
      if(c1>1e-28){
        const s1=2/c1,dr=s1*(v1x*rLx+v1y*rLy+v1z*rLz),dt=s1*(v1x*tLx+v1y*tLy+v1z*tLz);
        rLx-=v1x*dr;rLy-=v1y*dr;rLz-=v1z*dr;tLx-=v1x*dt;tLy-=v1y*dt;tLz-=v1z*dt;
      }
      const v2x=T[n]-tLx,v2y=T[n+1]-tLy,v2z=T[n+2]-tLz,c2=v2x*v2x+v2y*v2y+v2z*v2z;
      let rNx=rLx,rNy=rLy,rNz=rLz;
      if(c2>1e-28){const s2=2*(v2x*rLx+v2y*rLy+v2z*rLz)/c2;rNx-=v2x*s2;rNy-=v2y*s2;rNz-=v2z*s2;}
      const tnx=T[n],tny=T[n+1],tnz=T[n+2],dp=rNx*tnx+rNy*tny+rNz*tnz;
      rNx-=tnx*dp;rNy-=tny*dp;rNz-=tnz*dp;
      const rl=Math.sqrt(rNx*rNx+rNy*rNy+rNz*rNz);
      if(rl>1e-30){const inv=1/rl;R[n]=rNx*inv;R[n+1]=rNy*inv;R[n+2]=rNz*inv;}else{R[n]=R[n+1]=R[n+2]=0;}
    }
    const qScratch=new Float64Array(10);
    function queryInto(t,out){
      t=c01(t);
      const tc=flipped?1-t:t,x=tc*N,i=x>=N?N-1:x|0,a=x-i,o0=3*i,o1=o0+3;
      const cf=cum[i]+(cum[i+1]-cum[i])*a;
      tangentInto(rawCurve,t,out,0);
      let tx=out[0],ty=out[1],tz=out[2];const tl=Math.sqrt(tx*tx+ty*ty+tz*tz);
      if(tl>1e-30){const inv=1/tl;tx*=inv;ty*=inv;tz*=inv;out[0]=tx;out[1]=ty;out[2]=tz;}else{tx=ty=tz=out[0]=out[1]=out[2]=0;}
      let rx=R[o0]+(R[o1]-R[o0])*a,ry=R[o0+1]+(R[o1+1]-R[o0+1])*a,rz=R[o0+2]+(R[o1+2]-R[o0+2])*a;
      const dp=rx*tx+ry*ty+rz*tz;rx-=tx*dp;ry-=ty*dp;rz-=tz*dp;
      const rl=Math.sqrt(rx*rx+ry*ry+rz*rz);
      if(rl>1e-30){const inv=1/rl;rx*=inv;ry*=inv;rz*=inv;out[3]=rx;out[4]=ry;out[5]=rz;}else{rx=ry=rz=out[3]=out[4]=out[5]=0;}
      out[6]=ty*rz-tz*ry;out[7]=tz*rx-tx*rz;out[8]=tx*ry-ty*rx;
      out[9]=flipped?1-cf:cf;
    }
    return {
      queryInto,
      query(t) {
        queryInto(t, qScratch);
        return {
          t: [qScratch[0], qScratch[1], qScratch[2]], r: [qScratch[3], qScratch[4], qScratch[5]],
          s: [qScratch[6], qScratch[7], qScratch[8]], f: qScratch[9]
        };
      },
      totalLen
    };
  }
  function idealArcSpeed(cVec,dUnit){
    return idealSpeedScalar(cVec[0],cVec[1],cVec[2],dUnit[0],dUnit[1],dUnit[2]);
  }
  function hermiteEval(A,B,da,db,s,out){
    const s2=s*s,s3=s2*s,h00=2*s3-3*s2+1,h10=s3-2*s2+s,h01=-2*s3+3*s2,h11=s3-s2;
    out[0]=h00*A[0]+h10*da[0]+h01*B[0]+h11*db[0];
    out[1]=h00*A[1]+h10*da[1]+h01*B[1]+h11*db[1];
    out[2]=h00*A[2]+h10*da[2]+h01*B[2]+h11*db[2];
  }
  function buildCrossDir(curve,d0Dir,d1Dir,fallbackInward,allowWorld,rmfN=64){
    const rmf=buildEdgeRMF(curve,rmfN),f0=rmf.query(0),f1=rmf.query(1);
    const g0=Math.acos(clamp(dot(d0Dir,f0.t),-1,1)),g1=Math.acos(clamp(dot(d1Dir,f1.t),-1,1));
    const n0pRaw=perp(d0Dir,f0.t),n1pRaw=perp(d1Dir,f1.t),l0=len(n0pRaw),l1=len(n1pRaw);
    let phi0=0,dPhi=0;
    if(l0>1e-6&&l1>1e-6){
      const n0p=mul(n0pRaw,1/l0),n1p=mul(n1pRaw,1/l1);
      phi0=Math.atan2(dot(n0p,f0.s),dot(n0p,f0.r));
      dPhi=Math.atan2(dot(n1p,f1.s),dot(n1p,f1.r))-phi0;
      while(dPhi>Math.PI)dPhi-=2*Math.PI;
      while(dPhi<=-Math.PI)dPhi+=2*Math.PI;
    }else if(l0>1e-6){
      const n0p=mul(n0pRaw,1/l0);phi0=Math.atan2(dot(n0p,f0.s),dot(n0p,f0.r));
    }else if(l1>1e-6){
      const n1p=mul(n1pRaw,1/l1);phi0=Math.atan2(dot(n1p,f1.s),dot(n1p,f1.r));
    }else{
      const fm=rmf.query(0.5);
      let hint=perp(sub(mix(curve[0],curve[3],0.5),bez(curve,0.5)),fm.t);
      if(len(hint)<1e-9&&fallbackInward)hint=perp(fallbackInward,fm.t);
      if(len(hint)>1e-9){hint=unit(hint);phi0=Math.atan2(dot(hint,fm.s),dot(hint,fm.r));}
    }
    let wWorld=0,wSlerp=null;
    if(allowWorld&&l0>1e-6&&l1>1e-6){
      const d0B1=add(mul(f1.t,Math.cos(g0)),mul(add(mul(f1.r,Math.cos(phi0)),mul(f1.s,Math.sin(phi0))),Math.sin(g0)));
      const eW=Math.acos(clamp(dot(d0Dir,d1Dir),-1,1)),eB=Math.acos(clamp(dot(d0B1,d1Dir),-1,1));
      if(eB>1e-6&&eW<0.35&&eW<0.45*eB){
        wSlerp=slerpPrep(d0Dir,d1Dir,null);
        const qTmp=new Float64Array(10),wTmp=new Float64Array(3);
        let minWorldSin=1;
        for(let i=1;i<16;i++){
          rmf.queryInto(i/16,qTmp);slerpInto(wSlerp,qTmp[9],wTmp,0);
          const cx=wTmp[1]*qTmp[2]-wTmp[2]*qTmp[1],cy=wTmp[2]*qTmp[0]-wTmp[0]*qTmp[2],cz=wTmp[0]*qTmp[1]-wTmp[1]*qTmp[0];
          const sn=Math.hypot(cx,cy,cz);if(sn<minWorldSin)minWorldSin=sn;
        }
        if(minWorldSin>0.15){
          const ratio=eW/(eB+1e-12);
          wWorld=(1-s5((ratio-0.15)/0.30))*(1-s5((eW-0.12)/0.23))*s5((minWorldSin-0.15)/0.25);
        }
      }
    }
    const s0=Math.sin(g0),s1=Math.sin(g1),useCot=s0>=1e-6&&s1>=1e-6;
    const c0s1=Math.cos(g0)*s1,c1s0=Math.cos(g1)*s0,s01=s0*s1;
    const qBuf=new Float64Array(10),wBuf=new Float64Array(9);
    function evalDirInto(t,out){
      rmf.queryInto(t,qBuf);
      const tx=qBuf[0],ty=qBuf[1],tz=qBuf[2],rx=qBuf[3],ry=qBuf[4],rz=qBuf[5],sx=qBuf[6],sy=qBuf[7],sz=qBuf[8],f=qBuf[9];
      const phi=phi0+f*dPhi,cp=Math.cos(phi),sp=Math.sin(phi);
      const rBx=rx*cp+sx*sp,rBy=ry*cp+sy*sp,rBz=rz*cp+sz*sp;
      let cg,sg;
      if(useCot){const num=(1-f)*c0s1+f*c1s0,hyp=Math.sqrt(num*num+s01*s01)||1;cg=num/hyp;sg=s01/hyp;}
      else{const g=g0+f*(g1-g0);cg=Math.cos(g);sg=Math.sin(g);}
      const dBx=tx*cg+rBx*sg,dBy=ty*cg+rBy*sg,dBz=tz*cg+rBz*sg;
      out[6]=tx;out[7]=ty;out[8]=tz;out[9]=f;
      if(wWorld<=1e-12){
        out[0]=dBx;out[1]=dBy;out[2]=dBz;out[3]=rBx;out[4]=rBy;out[5]=rBz;return;
      }
      slerpInto(wSlerp,f,wBuf,0);
      const dWx=wBuf[0],dWy=wBuf[1],dWz=wBuf[2];
      const dpT=dWx*tx+dWy*ty+dWz*tz;
      let rWx=dWx-tx*dpT,rWy=dWy-ty*dpT,rWz=dWz-tz*dpT;
      const rWl=Math.sqrt(rWx*rWx+rWy*rWy+rWz*rWz);
      if(rWl>1e-30){const inv=1/rWl;rWx*=inv;rWy*=inv;rWz*=inv;}else{rWx=rWy=rWz=0;}
      if(wWorld>=1-1e-12){
        out[0]=dWx;out[1]=dWy;out[2]=dWz;out[3]=rWx;out[4]=rWy;out[5]=rWz;return;
      }
      angularScalar(rBx,rBy,rBz,rWx,rWy,rWz,wWorld,wBuf,3);
      angularScalar(dBx,dBy,dBz,dWx,dWy,dWz,wWorld,wBuf,6);
      const Rx=wBuf[3],Ry=wBuf[4],Rz=wBuf[5],dx=wBuf[6],dy=wBuf[7],dz=wBuf[8];
      const dT=dx*tx+dy*ty+dz*tz,dR=Math.max(0,dx*Rx+dy*Ry+dz*Rz);
      const px=tx*dT+Rx*dR,py=ty*dT+Ry*dR,pz=tz*dT+Rz*dR,pl=Math.sqrt(px*px+py*py+pz*pz);
      if(pl>1e-12){const inv=1/pl;out[0]=px*inv;out[1]=py*inv;out[2]=pz*inv;}
      else{out[0]=Rx;out[1]=Ry;out[2]=Rz;}
      out[3]=Rx;out[4]=Ry;out[5]=Rz;
    }
    const dirTmp=new Float64Array(10);
    return {
      evalDirInto,
      evalDir(t) {
        evalDirInto(t, dirTmp);
        return {
          d: [dirTmp[0], dirTmp[1], dirTmp[2]], R: [dirTmp[3], dirTmp[4], dirTmp[5]],
          T: [dirTmp[6], dirTmp[7], dirTmp[8]], f: dirTmp[9]
        };
      },
      rmf,wWorld
    };
  }
  return {
    make(rawIn,options={}){
      const n=rawIn.length;
      if(n<2||n>5)throw Error("Supported side count: 2, 3, 4 or 5");
      const rawEdges=rawIn.map(e=>cloneEdge(e));
      for(let i=0;i<n;i++){
        const e=rawEdges[i];
        if(e.length!==4||e.some(p=>p.length!==3||p.some(v=>!Number.isFinite(v))))throw Error("Four finite 3D control points required");
        if(len(sub(e[3],rawEdges[(i+1)%n][0]))>1e-8)throw Error("Open boundary");
        if(len(sub(e[3],e[0]))<1e-9)throw Error("Degenerate edge");
      }
      const dom=Array.from({length:n},(_,i)=>[Math.cos(-Math.PI/2+2*Math.PI*i/n),Math.sin(-Math.PI/2+2*Math.PI*i/n)]);
      const quadTranslation=n===4&&!rawEdges.some(e=>e.pieces)&&[0,1].every(i=>{
        const a=rawEdges[i],b=rawEdges[i+2],d=sub(b[3],a[0]),sc=Math.max(len(d),len(sub(a[3],a[0])),1e-30);
        return a.every((p,k)=>len(sub(sub(b[3-k],p),d))<=1e-12*sc);
      });
      const quadRuled=(n!==4||quadTranslation||rawEdges.some(e=>e.pieces))?null:(()=>{
        function lineW(e){
          const d=sub(e[3],e[0]),l2=dot(d,d);if(!(l2>1e-24))return null;
          const w=e.map(p=>dot(sub(p,e[0]),d)/l2);
          if(w[1]<-1e-12||w[2]>1+1e-12||w[2]<w[1]||e.some((p,k)=>len(sub(sub(p,e[0]),mul(d,w[k])))>1e-10*Math.sqrt(l2)))return null;
          return w;
        }
        for(let base=0;base<2;base++){
          const a=lineW(rawEdges[(base+1)%4]),b=lineW(rawEdges[(base+3)%4].slice().reverse());
          if(a&&b&&a.every((v,k)=>Math.abs(v-b[k])<1e-10))return {base,w:a};
        }
        return null;
      })();
      const edges=(quadTranslation||quadRuled)?rawEdges:rawEdges.map(normalizeEdge);
      const arcMaps=options.arcMaps||null;
      function mapArcToBez(k,u){
        if(!arcMaps)return c01(u);
        const s=arcMaps[k];u=c01(u);let lo=0,hi=s.length-1;
        while(hi-lo>1){const m=lo+hi>>1;s[m].t<=u?lo=m:hi=m;}
        const dt=s[hi].t-s[lo].t;return s[lo].bezierT+(s[hi].bezierT-s[lo].bezierT)*(dt?(u-s[lo].t)/dt:0);
      }
      const center=mul(edges.reduce((acc,e)=>add(acc,e[0]),[0,0,0]),1/n);
      const rmfN=options.interactive?32:64;
      const sides=[];
      if(!quadTranslation&&!quadRuled){
        for(let k=0;k<n;k++){
          const prev=edges[(k+n-1)%n],next=edges[(k+1)%n];
          const d0Vec=mul(deriv(prev,1),-1),d1Vec=deriv(next,0);
          const pCh=len(sub(prev[3],prev[0])),nCh=len(sub(next[3],next[0]));
          const d0HasLen=len(d0Vec)>1e-12*pCh,d1HasLen=len(d1Vec)>1e-12*nCh;
          const d0Dir=d0HasLen?unit(d0Vec):unit(mul(tangentVector(prev,1),-1));
          const d1Dir=d1HasLen?unit(d1Vec):unit(tangentVector(next,0));
          const crossField=buildCrossDir(edges[k],d0Dir,d1Dir,sub(center,bez(edges[k],0.5)),n>2,rmfN);
          sides.push({d0Vec,d1Vec,d0HasLen,d1HasLen,d0Dir,d1Dir,crossField,len:crossField.rmf.totalLen});
        }
      }
      const btBuf=new Float64Array(10);
      function boundaryTransverseInto(k,nativeT,out,off=0){
        if(!quadTranslation&&!quadRuled){
          sides[k].crossField.evalDirInto(nativeT,btBuf);
          out[off]=btBuf[3];out[off+1]=btBuf[4];out[off+2]=btBuf[5];return out;
        }
        const v=boundaryTransverse(k,nativeT);out[off]=v[0];out[off+1]=v[1];out[off+2]=v[2];return out;
      }
      function boundaryTransverse(k,nativeT){
        if(quadTranslation){
          const tv=unit(tangentVector(edges[k],nativeT));
          const oth=unit(k%2===0?tangentVector(edges[1],k===0?0:1):tangentVector(edges[0],k===1?1:0));
          const cr=cross(tv,oth);return len(cr)>256*Number.EPSILON?unit(cross(unit(cr),tv)):[0,0,0];
        }
        if(quadRuled){
          const {base,w}=quadRuled,o=(k-base+4)%4,tv=unit(tangentVector(edges[k],nativeT));
          let d;
          if(o%2===0){const s=o===0?nativeT:1-nativeT;d=sub(bez(edges[base+2],1-s),bez(edges[base],s));}
          else{
            const l=o===1?1:0,y=o===1?nativeT:1-nativeT,u1=1-y,sc=3*u1*u1*y*w[1]+3*u1*y*y*w[2]+y*y*y;
            const A=edges[base],B=edges[(base+2)%4].slice().reverse();
            d=tangentVector(A.map((pt,j)=>mix(pt,B[j],sc)),l);
          }
          const cr=cross(tv,unit(d));return len(cr)>256*Number.EPSILON?unit(cross(unit(cr),tv)):[0,0,0];
        }
        sides[k].crossField.evalDirInto(nativeT,btBuf);
        return [btBuf[3],btBuf[4],btBuf[5]];
      }
      let evaluateInto,encSamplers=null;
      const ribBuf=new Float64Array(12),fABuf=new Float64Array(10),fBBuf=new Float64Array(10),vTmpA=new Float64Array(3),vTmpB=new Float64Array(3);
      if(quadTranslation){
        const origin=edges[0][3];
        evaluateInto = (u, v, out) => {
          bezInto(edges[0], u, vTmpA, 0);
          bezInto(edges[1], v, vTmpB, 0);
          out[0] = vTmpA[0] + vTmpB[0] - origin[0];
          out[1] = vTmpA[1] + vTmpB[1] - origin[1];
          out[2] = vTmpA[2] + vTmpB[2] - origin[2];
          return out;
        };
      }else if(quadRuled){
        const {base,w}=quadRuled;
        evaluateInto=(u,v,out)=>{
          const s=base?v:u,y=base?1-u:v,ym=1-y,sc=3*ym*ym*y*w[1]+3*ym*y*y*w[2]+y*y*y;
          bezInto(edges[base],s,vTmpA,0);bezInto(edges[base+2],1-s,vTmpB,0);
          out[0]=vTmpA[0]+sc*(vTmpB[0]-vTmpA[0]);out[1]=vTmpA[1]+sc*(vTmpB[1]-vTmpA[1]);out[2]=vTmpA[2]+sc*(vTmpB[2]-vTmpA[2]);return out;
        };
      }else if(n===4){
        const Lu=0.5*(sides[0].len+sides[2].len),Lv=0.5*(sides[1].len+sides[3].len);
        const taus=sides.map((S,k)=>{
          const opp=edges[(k+2)%4];
          const id0=idealArcSpeed(sub(opp[3],edges[k][0]),S.d0Dir),id1=idealArcSpeed(sub(opp[0],edges[k][3]),S.d1Dir);
          return [S.d0HasLen&&id0>1e-12?len(S.d0Vec)/id0:1,S.d1HasLen&&id1>1e-12?len(S.d1Vec)/id1:1];
        });
        function quadRibbonInto(sideA,sideB,flipAxis,p,rib){
          const s=flipAxis?1-c01(p):c01(p);
          bezInto(edges[sideA],s,rib,0);bezInto(edges[sideB],1-s,rib,3);
          const cx=rib[3]-rib[0],cy=rib[4]-rib[1],cz=rib[5]-rib[2];
          sides[sideA].crossField.evalDirInto(s,fABuf);sides[sideB].crossField.evalDirInto(1-s,fBBuf);
          const tA=taus[sideA],tB=taus[sideB];
          const mA=(tA[0]+fABuf[9]*(tA[1]-tA[0]))*idealSpeedScalar(cx,cy,cz,fABuf[0],fABuf[1],fABuf[2]);
          const mB=(tB[0]+fBBuf[9]*(tB[1]-tB[0]))*idealSpeedScalar(-cx,-cy,-cz,fBBuf[0],fBBuf[1],fBBuf[2]);
          rib[6]=fABuf[0]*mA;rib[7]=fABuf[1]*mA;rib[8]=fABuf[2]*mA;
          rib[9]=-fBBuf[0]*mB;rib[10]=-fBBuf[1]*mB;rib[11]=-fBBuf[2]*mB;
        }
        function evalQuadRibbon(sideA,sideB,flipAxis,p,s,out){
          quadRibbonInto(sideA,sideB,flipAxis,p,ribBuf);
          hermiteRib(ribBuf,s,out);
        }
        encSamplers=[{k:-1,fn:(p,rib)=>quadRibbonInto(0,2,false,p,rib)},{k:-1,fn:(p,rib)=>quadRibbonInto(3,1,true,p,rib)}];
        const rv=new Float64Array(3),ru=new Float64Array(3);
        evaluateInto=(u,v,out)=>{
          if(v<=1e-14)return bezInto(edges[0],c01(u),out,0);
          if(u>=1-1e-14)return bezInto(edges[1],c01(v),out,0);
          if(v>=1-1e-14)return bezInto(edges[2],1-c01(u),out,0);
          if(u<=1e-14)return bezInto(edges[3],1-c01(v),out,0);
          evalQuadRibbon(0,2,false,u,v,rv);evalQuadRibbon(3,1,true,v,u,ru);
          const du=Lu*u*(1-u),dv=Lv*v*(1-v),wv=(du*du)/(du*du+dv*dv||1);
          out[0]=ru[0]+(rv[0]-ru[0])*wv;out[1]=ru[1]+(rv[1]-ru[1])*wv;out[2]=ru[2]+(rv[2]-ru[2])*wv;return out;
        };
      }else if(n===3){
        const smoothCorner=[0,1,2].map(vIdx=>{
          const prev=edges[(vIdx+2)%3],next=edges[vIdx],c=dot(unit(mul(tangentVector(prev,1),-1)),unit(tangentVector(next,0)));
          return c>=-0.92?0:s5((-0.92-c)/0.075);
        });
        const triData=sides.map((S,k)=>{
          const oppV=edges[(k+2)%3][0],c0=sub(oppV,edges[k][0]),c1=sub(oppV,edges[k][3]);
          const id0=idealArcSpeed(c0,S.d0Dir),id1=idealArcSpeed(c1,S.d1Dir);
          const tau0=S.d0HasLen&&id0>1e-12?len(S.d0Vec)/id0:1,tau1=S.d1HasLen&&id1>1e-12?len(S.d1Vec)/id1:1;
          const ePrev=edges[(k+2)%3],eNext=edges[(k+1)%3];
          const arr0Vec=mul(deriv(ePrev,0),-1),arr1Vec=deriv(eNext,1);
          const a0Has=len(arr0Vec)>1e-12*len(sub(ePrev[3],ePrev[0])),a1Has=len(arr1Vec)>1e-12*len(sub(eNext[3],eNext[0]));
          const arr0Dir=a0Has?unit(arr0Vec):unit(mul(tangentVector(ePrev,0),-1)),arr1Dir=a1Has?unit(arr1Vec):unit(tangentVector(eNext,1));
          const aid0=idealArcSpeed(mul(c0,-1),mul(arr0Dir,-1)),aid1=idealArcSpeed(mul(c1,-1),mul(arr1Dir,-1));
          const atau0=a0Has&&aid0>1e-12?len(arr0Vec)/aid0:1,atau1=a1Has&&aid1>1e-12?len(arr1Vec)/aid1:1;
          const oppMid=sub(oppV,bez(edges[k],0.5));
          return {ox:oppV[0],oy:oppV[1],oz:oppV[2],tau0,tau1,dtau:tau1-tau0,atau0,atau1,datau:atau1-atau0,arrSlerp:slerpPrep(arr0Dir,arr1Dir,oppMid)};
        });
        function triRibbonInto(k,sArc,rib){
          const D=triData[k],S=sides[k],s=mapArcToBez(k,sArc);
          bezInto(edges[k],s,rib,0);
          rib[3]=D.ox;rib[4]=D.oy;rib[5]=D.oz;
          const cx=D.ox-rib[0],cy=D.oy-rib[1],cz=D.oz-rib[2];
          S.crossField.evalDirInto(s,fABuf);
          const f=fABuf[9],mA=(D.tau0+f*D.dtau)*idealSpeedScalar(cx,cy,cz,fABuf[0],fABuf[1],fABuf[2]);
          slerpInto(D.arrSlerp,f,vTmpA,0);
          const mB=(D.atau0+f*D.datau)*idealSpeedScalar(-cx,-cy,-cz,-vTmpA[0],-vTmpA[1],-vTmpA[2]);
          rib[6]=fABuf[0]*mA;rib[7]=fABuf[1]*mA;rib[8]=fABuf[2]*mA;
          rib[9]=vTmpA[0]*mB;rib[10]=vTmpA[1]*mB;rib[11]=vTmpA[2]*mB;
          return s;
        }
        function evalTriRibbon(k,sArc,h,useWarp,out){
          const s=triRibbonInto(k,sArc,ribBuf);
          const hw=useWarp?h+s*(1-s)*h*(1-h):h;
          hermiteRib(ribBuf,hw,out);
        }
        encSamplers=[0,1,2].map(k=>({k,fn:(p,rib)=>triRibbonInto(k,p,rib)}));
        const r0=new Float64Array(3),r1=new Float64Array(3),r2=new Float64Array(3);
        let smoothApex=-1,maxSC=0;for(let i=0;i<3;i++)if(smoothCorner[i]>maxSC){maxSC=smoothCorner[i];smoothApex=i;}
        const otherSC=smoothApex>=0?Math.max(smoothCorner[(smoothApex+1)%3],smoothCorner[(smoothApex+2)%3]):0;
        const apexBlend=(smoothApex>=0&&otherSC<0.2)?maxSC:0;
        const oppSide=(smoothApex+1)%3,oppSide1=(oppSide+1)%3;
        evaluateInto=(u,v,out)=>{
          const b0=Math.max(0,1-u-v),b1=Math.max(0,u),b2=Math.max(0,v),eps=1e-13;
          if(b2<=eps)return bezInto(edges[0],mapArcToBez(0,b1/(b0+b1||1)),out,0);
          if(b0<=eps)return bezInto(edges[1],mapArcToBez(1,b2/(b1+b2||1)),out,0);
          if(b1<=eps)return bezInto(edges[2],mapArcToBez(2,b0/(b2+b0||1)),out,0);
          if(apexBlend>=1-1e-9){
            const bA=oppSide===0?b0:oppSide===1?b1:b2,bB=oppSide1===0?b0:oppSide1===1?b1:b2,bS=smoothApex===0?b0:smoothApex===1?b1:b2;
            evalTriRibbon(oppSide,bB/(bA+bB),bS,false,out);return out;
          }
          evalTriRibbon(0,b1/(b0+b1),b2,true,r0);evalTriRibbon(1,b2/(b1+b2),b0,true,r1);evalTriRibbon(2,b0/(b2+b0),b1,true,r2);
          const w0=b0*b1*b0*b1,w1=b1*b2*b1*b2,w2=b2*b0*b2*b0,inv=1/(w0+w1+w2||1);
          out[0]=(r0[0]*w0+r1[0]*w1+r2[0]*w2)*inv;out[1]=(r0[1]*w0+r1[1]*w1+r2[1]*w2)*inv;out[2]=(r0[2]*w0+r1[2]*w1+r2[2]*w2)*inv;
          if(apexBlend>1e-9){
            const bA=oppSide===0?b0:oppSide===1?b1:b2,bB=oppSide1===0?b0:oppSide1===1?b1:b2,bS=smoothApex===0?b0:smoothApex===1?b1:b2;
            evalTriRibbon(oppSide,bB/(bA+bB),bS,false,r0);
            out[0]+=(r0[0]-out[0])*apexBlend;out[1]+=(r0[1]-out[1])*apexBlend;out[2]+=(r0[2]-out[2])*apexBlend;
          }
          return out;
        };
      }else if(n===2){
        function digonRibbonInto(u,rib){
          const t0=mapArcToBez(0,u),t1=mapArcToBez(1,1-u);
          bezInto(edges[0],t0,rib,0);bezInto(edges[1],t1,rib,3);
          const cx=rib[3]-rib[0],cy=rib[4]-rib[1],cz=rib[5]-rib[2];
          sides[0].crossField.evalDirInto(t0,fABuf);sides[1].crossField.evalDirInto(t1,fBBuf);
          let cT=cx*fABuf[6]+cy*fABuf[7]+cz*fABuf[8],cR=Math.max(0,cx*fABuf[3]+cy*fABuf[4]+cz*fABuf[5]),m=Math.hypot(cT,cR);
          let d0x,d0y,d0z;
          if(m>1e-12){const it=cT/m,ir=cR/m;d0x=fABuf[6]*it+fABuf[3]*ir;d0y=fABuf[7]*it+fABuf[4]*ir;d0z=fABuf[8]*it+fABuf[5]*ir;}
          else{d0x=fABuf[3];d0y=fABuf[4];d0z=fABuf[5];}
          cT=-(cx*fBBuf[6]+cy*fBBuf[7]+cz*fBBuf[8]);cR=Math.max(0,-(cx*fBBuf[3]+cy*fBBuf[4]+cz*fBBuf[5]));m=Math.hypot(cT,cR);
          let d1x,d1y,d1z;
          if(m>1e-12){const it=cT/m,ir=cR/m;d1x=fBBuf[6]*it+fBBuf[3]*ir;d1y=fBBuf[7]*it+fBBuf[4]*ir;d1z=fBBuf[8]*it+fBBuf[5]*ir;}
          else{d1x=fBBuf[3];d1y=fBBuf[4];d1z=fBBuf[5];}
          const m0=idealSpeedScalar(cx,cy,cz,d0x,d0y,d0z),m1=idealSpeedScalar(-cx,-cy,-cz,d1x,d1y,d1z);
          rib[6]=d0x*m0;rib[7]=d0y*m0;rib[8]=d0z*m0;
          rib[9]=-d1x*m1;rib[10]=-d1y*m1;rib[11]=-d1z*m1;
        }
        encSamplers=[{k:0,fn:(p,rib)=>digonRibbonInto(p,rib)}];
        evaluateInto=(u,v,out)=>{
          if(u<=0){const p=edges[0][0];out[0]=p[0];out[1]=p[1];out[2]=p[2];return out;}
          if(u>=1){const p=edges[0][3];out[0]=p[0];out[1]=p[1];out[2]=p[2];return out;}
          if(v<=1e-14)return bezInto(edges[0],mapArcToBez(0,u),out,0);
          if(v>=1-1e-14)return bezInto(edges[1],mapArcToBez(1,1-u),out,0);
          digonRibbonInto(c01(u),ribBuf);
          hermiteRib(ribBuf,v,out);return out;
        };
      }else if(n===5){
        const scaleL=1/(2*Math.sin(Math.PI/5)*Math.cos(Math.PI/5));
        const lines=dom.map((A,i)=>{const B=dom[(i+1)%5];return [(A[1]-B[1])*scaleL,(B[0]-A[0])*scaleL,(A[0]*B[1]-B[0]*A[1])*scaleL];});
        const vertexNormals=Array.from({length:5},(_,j)=>unit(cross(unit(tangentVector(edges[j],0)),unit(mul(tangentVector(edges[(j+4)%5],1),-1)))));
        function lagrange5Into(flat,s,out,off){
          const x = 4 * s, w0 = (x - 1) * (x - 2) * (x - 3) * (x - 4) / 24,
            w1 = -x * (x - 2) * (x - 3) * (x - 4) / 6, w2 = x * (x - 1) * (x - 3) * (x - 4) / 4,
            w3 = -x * (x - 1) * (x - 2) * (x - 4) / 6, w4 = x * (x - 1) * (x - 2) * (x - 3) / 24;
          out[off]=w0*flat[0]+w1*flat[3]+w2*flat[6]+w3*flat[9]+w4*flat[12];
          out[off+1]=w0*flat[1]+w1*flat[4]+w2*flat[7]+w3*flat[10]+w4*flat[13];
          out[off+2]=w0*flat[2]+w1*flat[5]+w2*flat[8]+w3*flat[11]+w4*flat[14];
        }
        const aim=(cVec,T,R)=>{const cT=dot(cVec,T),cR=dot(cVec,R),m=Math.hypot(cT,cR);return m>1e-12?add(mul(T,cT/m),mul(R,cR/m)):R;};
        const pentData=sides.map((S,k)=>{
          const opp0=edges[(k+3)%5],opp1=edges[(k+2)%5];
          const P0=opp0[3],P1=bez(opp0,0.5),P2=opp0[0],P3=bez(opp1,0.5),P4=opp1[0];
          const ePrev=edges[(k+4)%5],eNext=edges[(k+1)%5];
          const arr0Vec=mul(deriv(ePrev,0),-1),arr1Vec=deriv(eNext,1);
          const a0Has=len(arr0Vec)>1e-12*len(sub(ePrev[3],ePrev[0])),a1Has=len(arr1Vec)>1e-12*len(sub(eNext[3],eNext[0]));
          const D0=a0Has?unit(arr0Vec):unit(mul(tangentVector(ePrev,0),-1)),D4=a1Has?unit(arr1Vec):unit(tangentVector(eNext,1));
          const fOpp0=sides[(k+3)%5].crossField.evalDir(0.5),fOpp1=sides[(k+2)%5].crossField.evalDir(0.5);
          const D1=mul(aim(sub(bez(edges[k],0.25),P1),fOpp0.T,fOpp0.R),-1),D3=mul(aim(sub(bez(edges[k],0.75),P3),fOpp1.T,fOpp1.R),-1);
          const vn=vertexNormals[(k+3)%5],cm=sub(P2,bez(edges[k],0.5));
          let D2=len(vn)>0.5?unit(perp(cm,vn)):unit(add(D0,D4));if(dot(D2,cm)<0)D2=mul(D2,-1);
          const c0=sub(P0,edges[k][0]),c1=sub(P4,edges[k][3]),id0=idealArcSpeed(c0,S.d0Dir),id1=idealArcSpeed(c1,S.d1Dir);
          const tau0=S.d0HasLen&&id0>1e-12?len(S.d0Vec)/id0:1,tau1=S.d1HasLen&&id1>1e-12?len(S.d1Vec)/id1:1;
          const aid0=idealArcSpeed(mul(c0,-1),mul(D0,-1)),aid1=idealArcSpeed(mul(c1,-1),mul(D4,-1));
          const atau0=a0Has&&aid0>1e-12?len(arr0Vec)/aid0:1,atau1=a1Has&&aid1>1e-12?len(arr1Vec)/aid1:1;
          return {
            ptsFlat: Float64Array.of(...P0, ...P1, ...P2, ...P3, ...P4),
            dirsFlat: Float64Array.of(...D0, ...D1, ...D2, ...D3, ...D4),
            tau0,
            dtau: tau1 - tau0,
            atau0,
            datau: atau1 - atau0
          };
        });
        function pentRibbonInto(k,sArc,rib){
          const D=pentData[k],S=sides[k],u=c01(sArc),s=mapArcToBez(k,u);
          bezInto(edges[k],s,rib,0);lagrange5Into(D.ptsFlat,u,rib,3);
          const cx=rib[3]-rib[0],cy=rib[4]-rib[1],cz=rib[5]-rib[2];
          S.crossField.evalDirInto(s,fABuf);
          const f=fABuf[9],mA=(D.tau0+f*D.dtau)*idealSpeedScalar(cx,cy,cz,fABuf[0],fABuf[1],fABuf[2]);
          lagrange5Into(D.dirsFlat,f,vTmpA,0);
          const al=Math.hypot(vTmpA[0],vTmpA[1],vTmpA[2]);
          let ax=0,ay=0,az=0;if(al>1e-30){const inv=1/al;ax=vTmpA[0]*inv;ay=vTmpA[1]*inv;az=vTmpA[2]*inv;}
          const mB=(D.atau0+f*D.datau)*idealSpeedScalar(-cx,-cy,-cz,-ax,-ay,-az);
          rib[6]=fABuf[0]*mA;rib[7]=fABuf[1]*mA;rib[8]=fABuf[2]*mA;
          rib[9]=ax*mB;rib[10]=ay*mB;rib[11]=az*mB;
        }
        encSamplers=[0,1,2,3,4].map(k=>({k,fn:(p,rib)=>pentRibbonInto(k,p,rib)}));
        const alphaH=2/Math.cos(Math.PI/5),ds=new Float64Array(5),tmp=new Float64Array(3);
        evaluateInto=(x,y,out)=>{
          for(let i=0;i<5;i++){const L=lines[i];ds[i]=Math.abs(L[0]*x+L[1]*y+L[2]);}
          for(let i=0;i<5;i++)if(ds[i]<1e-12){
            const dp=ds[(i+4)%5],dn=ds[(i+1)%5];
            return bezInto(edges[i],mapArcToBez(i,dp/(dp+dn||1)),out,0);
          }
          let sumW=0,px=0,py=0,pz=0;
          for(let k=0;k<5;k++){
            let w=1;for(let j=0;j<5;j++)if(j!==k)w*=ds[j]*ds[j];
            sumW+=w;
            const dp=ds[(k+4)%5],dn=ds[(k+1)%5],s=dp/(dp+dn||1),d2=ds[(k+2)%5],d3=ds[(k+3)%5];
            const h=ds[k]/(ds[k]+alphaH*(d2*d3)/(d2+d3||1)||1);
            pentRibbonInto(k,s,ribBuf);
            hermiteRib(ribBuf,h,tmp);
            px+=tmp[0]*w;py+=tmp[1]*w;pz+=tmp[2]*w;
          }
          const inv=1/(sumW||1);out[0]=px*inv;out[1]=py*inv;out[2]=pz*inv;return out;
        };
      }
      const evalArr=(u,v)=>{const o=new Float64Array(3);evaluateInto(u,v,o);return [o[0],o[1],o[2]];};
      const diff=(u,v)=>{
        const h=1e-6,p=evalArr(u,v);
        const u0=n===4||n===2?Math.max(0,u-h):u-h,u1=n===4||n===2?Math.min(1,u+h):u+h;
        const v0=n===4||n===2?Math.max(0,v-h):v-h,v1=n===4||n===2?Math.min(1,v+h):v+h;
        const du=mul(sub(evalArr(u1,v),evalArr(u0,v)),1/(u1-u0||1));
        const dv=mul(sub(evalArr(u,v1),evalArr(u,v0)),1/(v1-v0||1));
        return {p,du,dv};
      };
      function enclosure(){
        const lo=[Infinity,Infinity,Infinity],hi=[-Infinity,-Infinity,-Infinity];
        const inc=(k,a,b=a)=>{if(a<lo[k])lo[k]=a;if(b>hi[k])hi[k]=b;};
        for(const edge of rawEdges.flatMap(e=>e.pieces||[e]))for(const pt of edge)for(let k=0;k<3;k++)inc(k,pt[k]);
        if(quadTranslation){
          for(let k=0;k<3;k++){
            const a=edges[0].map(p=>p[k]),b=edges[1].map(p=>p[k]);
            inc(k,Math.min(...a)+Math.min(...b)-edges[0][3][k],Math.max(...a)+Math.max(...b)-edges[0][3][k]);
          }
        }else if(encSamplers){
          const M=24,pad=[0,0,0],cur=new Float64Array(12),prev=new Float64Array(12),inv3=1/3;
          for(const sp of encSamplers){
            const ts=[];
            for(let i=0;i<=M;i++)ts.push(i/M);
            if(arcMaps&&sp.k>=0&&arcMaps[sp.k])for(const q of arcMaps[sp.k])ts.push(q.t);
            ts.sort((a,b)=>a-b);
            let hasPrev=false;
            for(let i=0;i<ts.length;i++){
              if(i&&ts[i]-ts[i-1]<1e-12)continue;
              sp.fn(ts[i],ribBuf);
              for(let k=0;k<3;k++){
                const b0=ribBuf[k],b3=ribBuf[3+k],b1=b0+ribBuf[6+k]*inv3,b2=b3-ribBuf[9+k]*inv3;
                cur[k]=b0;cur[3+k]=b1;cur[6+k]=b2;cur[9+k]=b3;
                const mn=Math.min(b0,b1,b2,b3),mx=Math.max(b0,b1,b2,b3);
                if(mn<lo[k])lo[k]=mn;if(mx>hi[k])hi[k]=mx;
                if(hasPrev){
                  const d0=Math.abs(b0-prev[k]),d1=Math.abs(b1-prev[3+k]),d2=Math.abs(b2-prev[6+k]),d3=Math.abs(b3-prev[9+k]);
                  const dm=0.5*Math.max(d0,d1,d2,d3);if(dm>pad[k])pad[k]=dm;
                }
              }
              prev.set(cur);hasPrev=true;
            }
          }
          for(let k=0;k<3;k++){lo[k]-=pad[k];hi[k]+=pad[k];}
        }
        const sc=Math.max(1,...lo.map(Math.abs),...hi.map(Math.abs)),guard=8192*Number.EPSILON*sc+2**-100;
        return lo.every((v,k)=>Number.isFinite(v)&&Number.isFinite(hi[k]))?{min:lo.map(v=>v-guard),max:hi.map(v=>v+guard)}:null;
      }
      return {
        evaluate:evalArr,evaluateInto,differential:diff,tangents:diff,
        boundaryTransverse,boundaryTransverseInto,field:boundaryTransverse,enclosure,
        edges,n,options,domain:dom,quadTranslation,quadRuled
      };
    },
    bez,deriv,tangentVector,cloneEdge,add,sub,mul,dot,cross,len,unit,mix,rotation,rotate,angular
  };
})(),n=(()=>{
      var e = (e, t) => [e[0] + t[0], e[1] + t[1], e[2] + t[2]],
        t = (e, t) => [e[0] * t, e[1] * t, e[2] * t], n = e => Math.hypot(e[0], e[1], e[2]);
      function r(e, t) {
        let [n, r, s, o] = e, a = 1 - t, i = a * a, l = t * t
        ;
        return [
          a * i * n[0] + 3 * i * t * r[0] + 3 * a * l * s[0] + l * t * o[0],
          a * i * n[1] + 3 * i * t * r[1] + 3 * a * l * s[1] + l * t * o[1],
          a * i * n[2] + 3 * i * t * r[2] + 3 * a * l * s[2] + l * t * o[2]
        ]
      }
      function s(e, t) {
        let [n, r, s, o] = e, a = 1 - t
        ;
        return [
          3 * a * a * (r[0] - n[0]) + 6 * a * t * (s[0] - r[0]) + 3 * t * t * (o[0] - s[0]),
          3 * a * a * (r[1] - n[1]) + 6 * a * t * (s[1] - r[1]) + 3 * t * t * (o[1] - s[1]),
          3 * a * a * (r[2] - n[2]) + 6 * a * t * (s[2] - r[2]) + 3 * t * t * (o[2] - s[2])
        ]
      }
      function o(e, r, o = 0) {
        let a = s(e, r), i = n(a);
        if (i > 1e-11) return t(a, 1 / i)
        ;
        let l = o || (r >= 1 ? -1 : 1);
        for (let o = 1e-8; o <= .01; o *= 10)
          if (a = s(e, Math.max(0, Math.min(1, r + l * o))), i = n(a), i > 1e-11)
          return t(a, 1 / i);
        return [0, 0, 0]
      }
      function a(e, t) {
        let r = s(e, t), o = (i = r, (a = r)[0] * i[0] + a[1] * i[1] + a[2] * i[2]);
        var a, i
;return o<1e-22?0:n(((e,t)=>[e[1]*t[2]-e[2]*t[1],e[2]*t[0]-e[0]*t[2],e[0]*t[1]-e[1]*t[0]])(r,function(e,t){let[n,r,s,o]=e
          ;
          return [
            6 * ((1 - t) * (s[0] - 2 * r[0] + n[0]) + t * (o[0] - 2 * s[0] + r[0])),
            6 * ((1 - t) * (s[1] - 2 * r[1] + n[1]) + t * (o[1] - 2 * s[1] + r[1])),
            6 * ((1 - t) * (s[2] - 2 * r[2] + n[2]) + t * (o[2] - 2 * s[2] + r[2]))
          ]
        }(e, t))) / o
  }
  function i(e, t, n) {
    let r = (t + n) / 2;
    return (n - t) * (a(e, t) + 4 * a(e, r) + a(e, n)) / 6
  }
      function l(e, t, n, r, s = 0, o = i(e, t, n), a = []) {
        let c = (t + n) / 2, u = i(e, t, c), h = i(e, c, n), f = u + h;
        return s >= 22 || Math.abs(f - o) <= 15 * r ?
          (a.push({ a: t, b: n, theta: Math.max(0, f + (f - o) / 15) }), a) :
          (l(e, t, c, r / 2, s + 1, u, a), l(e, c, n, r / 2, s + 1, h, a), a)
      }
      function c(e) {
        let t = function(e) {
          let t = 1e-9 * Math.max(1,
            ...e.slice(1).map((t, r) => {
                return s = t, o = e[r],
                n(((e, t) => [e[0] - t[0], e[1] - t[1], e[2] - t[2]])(s, o));
                var s, o
              })
          ), r = [], o = n(s(e, 0));
          for (let a = 1; a < 256; a++) {
            let i = n(s(e, a / 256)), l = n(s(e, (a + 1) / 256));
            if (i <= o && i <= l) {
          let o = (a - 1) / 256, i = (a + 1) / 256;
          for (let t = 0; t < 40; t++) {
            let t = o + (i - o) / 3, r = i - (i - o) / 3;
            n(s(e, t)) < n(s(e, r)) ? i = r : o = t
          }
          let l = (o + i) / 2;
          n(s(e, l)) <= t && !r.some(e => Math.abs(e - l) < 1e-6) && r.push(l)
        }
        o = i
      }
      return r
    }(e), r = [0, ...t, 1].sort((e, t) => e - t), o = []
        ;
        for (let t = 1; t < r.length; t++) {
          let n = r[t - 1], s = r[t];
          s - n > 1e-12 && l(e, n, s, 1e-9, 0, i(e, n, s), o)
        }
        let a = 0, c = [{ t: 0, theta: 0 }];
        for (let e of o) a += e.theta, c.push({ t: e.b, theta: a });
        return { table: c, total: a, stationary: t }
      }
      const h = new Map;
      function f(e,t){
        const n=t+"|"+frameValueKey(e),cached=h.get(n);
        if(cached)return cached;
        const relative=e.map(p=>p.map((x,k)=>x-e[0][k]));
        const p=U(relative,t).map(knot=>({
          ...knot,position:r(e,knot.t),exactTangent:o(e,knot.t)
        }));
  return h.set(n, p), h.size > 2048 && h.delete(h.keys().next().value), p
}
return {
  sampleSplineSegment: function(t, n, r = t.approximation) {
    let s = function(t, n) {
      let r = "string" == typeof n ? t.segments[n] : n
          ;
          if (!r) return null;
          let s = t.vertices[r.a], o = t.vertices[r.b];
          return s && o ? [s, e(s, r.ha), e(o, r.hb), o] : null
        }(t, n), o = t.segments[n];
        return s && o ? f(s, Math.max(1, Math.round(+o.approximation?.angle || +r?.angle || 10))).map(
          e => ({
              ...e,
        position: e.position.slice(), exactTangent: e.exactTangent.slice(), originalSpanID: n,
        hardOrSoft: e.t <= 1e-9 || e.t >= 1 - 1e-9 ? o.soft ? "soft" : "hard" : "soft" })) : []
}, cachedAngleSamples: f, cubicPoint: r, cubicDerivative: s, angleMap: c, clearCache: () => h.clear() }
})(),p=(()=>{
  const algoNames={2:"digon-rmf-hybrid",3:"triangle-rmf-hybrid",4:"quad-rmf-hybrid",5:"pentagon-rmf-hybrid"};
  const domCache=new Map,preparedSet=new WeakSet;
  const isPt=e=>(Array.isArray(e)||ArrayBuffer.isView(e))&&e.length===3&&e.every(Number.isFinite);
  const samePt=(a,b)=>a[0]===b[0]&&a[1]===b[1]&&a[2]===b[2];
  const dist=(a,b)=>Math.hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]);
  const arr3=e=>Array.from(e);
  const {dot,cross}=t,err=m=>new Error("SurfaceBuilder: "+m);
  const clamp=(x,lo,hi)=>Math.max(lo,Math.min(hi,x));
  function vecAngle(ax,ay,az,bx,by,bz){
    const la=Math.sqrt(ax*ax+ay*ay+az*az),lb=Math.sqrt(bx*bx+by*by+bz*bz);
    if(la<1e-18||lb<1e-18)return 0;
    return Math.acos(clamp((ax*bx+ay*by+az*bz)/(la*lb),-1,1));
  }
  function triNormal(pos,a,b,c,out){
    const ax=pos[3*a],ay=pos[3*a+1],az=pos[3*a+2];
    const ux=pos[3*b]-ax,uy=pos[3*b+1]-ay,uz=pos[3*b+2]-az;
    const vx=pos[3*c]-ax,vy=pos[3*c+1]-ay,vz=pos[3*c+2]-az;
    const nx=uy*vz-uz*vy,ny=uz*vx-ux*vz,nz=ux*vy-uy*vx,l=Math.sqrt(nx*nx+ny*ny+nz*nz);
    if(l>1e-24){const inv=1/l;out[0]=nx*inv;out[1]=ny*inv;out[2]=nz*inv;return l;}
    out[0]=out[1]=out[2]=0;return 0;
  }
  function minTriSin(pos,a,b,c){
    const ax=pos[3*a],ay=pos[3*a+1],az=pos[3*a+2],bx=pos[3*b],by=pos[3*b+1],bz=pos[3*b+2],cx=pos[3*c],cy=pos[3*c+1],cz=pos[3*c+2];
    const ux=bx-ax,uy=by-ay,uz=bz-az,vx=cx-ax,vy=cy-ay,vz=cz-az,wx=cx-bx,wy=cy-by,wz=cz-bz;
    const la=Math.sqrt(ux*ux+uy*uy+uz*uz),lb=Math.sqrt(vx*vx+vy*vy+vz*vz),lc=Math.sqrt(wx*wx+wy*wy+wz*wz);
    if(la<1e-15||lb<1e-15||lc<1e-15)return 0;
    const nx=uy*vz-uz*vy,ny=uz*vx-ux*vz,nz=ux*vy-uy*vx,a2=Math.sqrt(nx*nx+ny*ny+nz*nz);
    return Math.min(a2/(la*lb),a2/(la*lc),a2/(lb*lc));
  }
  function optimizeInteriorFlips(pos,uv,indices,boundaryCount,maxPasses=4){
    if(indices.length<6)return 0;
    const numT=(indices.length/3)|0;
    const isBnd=(u,v)=>u<boundaryCount&&v<boundaryCount&&(Math.abs(u-v)===1||(u===0&&v===boundaryCount-1)||(v===0&&u===boundaryCount-1));
    const edgeToHalf=new Map,opp=new Int32Array(indices.length).fill(-1);
    const key=(u,v)=>u<v?u*4294967296+v:v*4294967296+u;
    for(let h=0;h<indices.length;h++){
      const tr=(h/3)|0,k=h%3,u=indices[h],v=indices[tr*3+(k+1)%3],ek=key(u,v),o=edgeToHalf.get(ek);
      if(o===undefined)edgeToHalf.set(ek,h);else{opp[h]=o;opp[o]=h;}
    }
    const triN=new Float64Array(3*numT),triA=new Float64Array(numT),triS=new Float64Array(numT);
    const updateTri=tr=>{
      const o=3*tr,a=indices[o],b=indices[o+1],c=indices[o+2];
      const ax=pos[3*a],ay=pos[3*a+1],az=pos[3*a+2],bx=pos[3*b],by=pos[3*b+1],bz=pos[3*b+2],cx=pos[3*c],cy=pos[3*c+1],cz=pos[3*c+2];
      const ux=bx-ax,uy=by-ay,uz=bz-az,vx=cx-ax,vy=cy-ay,vz=cz-az,wx=cx-bx,wy=cy-by,wz=cz-bz;
      const nx=uy*vz-uz*vy,ny=uz*vx-ux*vz,nz=ux*vy-uy*vx,l=Math.sqrt(nx*nx+ny*ny+nz*nz);
      triA[tr]=l;
      if(l>1e-24){const inv=1/l;triN[o]=nx*inv;triN[o+1]=ny*inv;triN[o+2]=nz*inv;}else{triN[o]=triN[o+1]=triN[o+2]=0;}
      const la=Math.sqrt(ux*ux+uy*uy+uz*uz),lb=Math.sqrt(vx*vx+vy*vy+vz*vz),lc=Math.sqrt(wx*wx+wy*wy+wz*wz);
      triS[tr]=(la<1e-15||lb<1e-15||lc<1e-15)?0:Math.min(l/(la*lb),l/(la*lc),l/(lb*lc));
    };
    for(let tr=0;tr<numT;tr++)updateTri(tr);
    const m1=new Float64Array(3),m2=new Float64Array(3);
    const uvCross=(a,b,c)=>(uv[2*b]-uv[2*a])*(uv[2*c+1]-uv[2*a+1])-(uv[2*b+1]-uv[2*a+1])*(uv[2*c]-uv[2*a]);
    const nbDot = (oh, nx, ny, nz) => {
      if (oh < 0) return 1;
      const tr = (oh / 3) | 0;
      if (triA[tr] <= 1e-24) return 1;
      const o = 3 * tr;
      return nx * triN[o] + ny * triN[o + 1] + nz * triN[o + 2];
    };
    let flips=0;
    for(let pass=0;pass<maxPasses;pass++){
      let pf=0;
      for(let h=0;h<indices.length;h++){
        const oh=opp[h];if(oh<h)continue;
        const t0=(h/3)|0,k0=h%3,t1=(oh/3)|0,k1=oh%3;
        const a=indices[t0*3+k0],b=indices[t0*3+(k0+1)%3],c=indices[t0*3+(k0+2)%3],d=indices[t1*3+(k1+2)%3];
        if(a===d||b===c||c===d||isBnd(a,b))continue;
        if(!(uvCross(a,b,c)>0&&uvCross(b,a,d)>0&&uvCross(a,d,c)>1e-14&&uvCross(d,b,c)>1e-14))continue;
        const b0=triNormal(pos,a,d,c,m1),b1=triNormal(pos,d,b,c,m2);
        if(b0<=1e-15||b1<=1e-15)continue;
        const n1x=triN[3*t0],n1y=triN[3*t0+1],n1z=triN[3*t0+2],n2x=triN[3*t1],n2y=triN[3*t1+1],n2z=triN[3*t1+2];
        const m1x=m1[0],m1y=m1[1],m1z=m1[2],m2x=m2[0],m2y=m2[1],m2z=m2[2];
        const h01=t0*3+(k0+1)%3,h02=t0*3+(k0+2)%3,h11=t1*3+(k1+1)%3,h12=t1*3+(k1+2)%3;
        const o01=opp[h01],o02=opp[h02],o11=opp[h11],o12=opp[h12];
        const oldCos=triA[t0]>1e-24&&triA[t1]>1e-24?(n1x*n2x+n1y*n2y+n1z*n2z):-1,newCos=m1x*m2x+m1y*m2y+m1z*m2z;
        const oldMinCos=Math.min(oldCos,nbDot(o01,n1x,n1y,n1z),nbDot(o02,n1x,n1y,n1z),nbDot(o11,n2x,n2y,n2z),nbDot(o12,n2x,n2y,n2z));
        const newMinCos=Math.min(newCos,nbDot(o11,m1x,m1y,m1z),nbDot(o02,m1x,m1y,m1z),nbDot(o12,m2x,m2y,m2z),nbDot(o01,m2x,m2y,m2z));
        const oldSin=Math.min(triS[t0],triS[t1]),newSin=Math.min(minTriSin(pos,a,d,c),minTriSin(pos,d,b,c));
        const flip = (newMinCos > oldMinCos + 0.004 && newSin >= oldSin * 0.45) ||
          (oldCos < 0.7 && newCos > oldCos + 0.05 && newSin >= oldSin * 0.5) ||
          (newSin > oldSin + 0.03 && newMinCos >= oldMinCos - 0.015) ||
          (newCos > oldCos + 0.005 && newMinCos >= oldMinCos - 0.002 && newSin >= oldSin - 0.02);
        if(!flip)continue;
        indices[t0*3]=a;indices[t0*3+1]=d;indices[t0*3+2]=c;
        indices[t1*3]=d;indices[t1*3+1]=b;indices[t1*3+2]=c;
        opp[t0*3]=o11;if(o11>=0)opp[o11]=t0*3;
        opp[t0*3+1]=t1*3+2;opp[t1*3+2]=t0*3+1;
        opp[t0*3+2]=o02;if(o02>=0)opp[o02]=t0*3+2;
        opp[t1*3]=o12;if(o12>=0)opp[o12]=t1*3;
        opp[t1*3+1]=o01;if(o01>=0)opp[o01]=t1*3+1;
        updateTri(t0);updateTri(t1);
        flips++;pf++;
      }
      if(!pf)break;
    }
    return flips;
  }
  function stitchStripParam(A,tA,B,tB,emit){
    if(B.length===1){const c=B[0];for(let i=0;i<A.length-1;i++)emit(A[i],A[i+1],c);return;}
    if(A.length===1){const c=A[0];for(let j=0;j<B.length-1;j++)emit(c,B[j+1],B[j]);return;}
    let i=0,j=0;
    while(i<A.length-1||j<B.length-1){
      let advA;
      if(i===A.length-1)advA=false;
      else if(j===B.length-1)advA=true;
      else advA=(tA[i]+tA[i+1])<=(tB[j]+tB[j+1]);
      if(advA){emit(A[i],A[i+1],B[j]);i++;}else{emit(A[i],B[j+1],B[j]);j++;}
    }
  }
  function sampleMonotone(arr,f){
    const x=clamp(f,0,1)*(arr.length-1),i=Math.min(arr.length-2,Math.floor(x));
    return arr[i]+(arr[i+1]-arr[i])*(x-i);
  }
  function distributeParams(cdf,K,bndA,bndB){
    const out=new Float64Array(K+1);out[0]=0;out[K]=1;
    const n=cdf.length-1,total=cdf[n];
    for(let k=1;k<K;k++){
      const f=k/K;let p=f;
      if(total>1e-12){
        const target=f*total;let lo=0,hi=n;
        while(hi-lo>1){const m=lo+hi>>1;cdf[m]<=target?lo=m:hi=m;}
        const d=cdf[hi]-cdf[lo];p=(lo+(d>1e-15?(target-cdf[lo])/d:0))/n;
      }
      if(bndA&&bndB)p=0.65*p+0.35*0.5*(sampleMonotone(bndA,f)+sampleMonotone(bndB,f));
      out[k]=p;
    }
    for(let k=1;k<K;k++)if(out[k]<=out[k-1]+1e-9)out[k]=out[k-1]+(1-out[k-1])/(K-k+1);
    return out;
  }
  function pairRails(tA,tB){
    const cA=tA.length-1,cB=tB.length-1;
    if(cA===cB)return Array.from({length:cA+1},(_,i)=>({iA:i,iB:i}));
    const pairs=[{iA:0,iB:0}];let i=0,j=0;
    while(i<cA||j<cB){
      if(i===cA){j++;pairs.push({iA:i,iB:j});}
      else if(j===cB){i++;pairs.push({iA:i,iB:j});}
      else{
        const nA=tA[i+1],nB=tB[j+1],step=Math.min(nA-tA[i],nB-tB[j]);
        if(Math.abs(nA-nB)<=0.55*step||(cA-i===cB-j)){i++;j++;pairs.push({iA:i,iB:j});}
        else if(nA<nB){i++;pairs.push({iA:i,iB:j});}
        else{j++;pairs.push({iA:i,iB:j});}
      }
    }
    return pairs;
  }
  function parseCfg(o={},a={}){
    const ang=a.angleMax??o.angleMax??8,pr=a.probes??o.probes??64,mv=a.maxVertices??o.maxVertices??25e4,ax=a.axis??o.axis??"auto";
    if(!Number.isFinite(ang)||ang<1||ang>180||!Number.isInteger(ang))throw new RangeError("SurfaceBuilder: angleMax must be an integer in [1,180]");
    if(!Number.isSafeInteger(pr)||pr<9||pr>1024)throw new RangeError("SurfaceBuilder: probes must be in [9,1024]");
    if(!Number.isSafeInteger(mv)||mv<6||mv>2e6)throw new RangeError("SurfaceBuilder: invalid vertex budget");
    if(!["auto","u","v"].includes(ax))throw err("axis must be auto, u or v");
    const fp=a.fastPaths??o.fastPaths??true;if(typeof fp!=="boolean")throw err("fastPaths must be boolean");
    return {angle:ang,probes:pr,maxVertices:mv,axis:ax,fastPaths:fp,template:"sector"};
  }
  function parseEdge(e){
    const cp=Array.isArray(e)?e:e?.controlPoints;
    if(!Array.isArray(cp)||cp.length!==4||!cp.every(isPt))throw err("each curve needs four finite 3D control points");
    const r=cp.map(arr3),pcs=e.pieces||cp.pieces,kn=e.knots||cp.knots;
    if(pcs){
      if (!Array.isArray(pcs) || !pcs.length || !kn || kn.length !== pcs.length + 1 ||
          kn[0] !== 0 || kn.at(-1) !== 1)
        throw err("pieces require explicit increasing knots from 0 to 1");
      r.pieces=pcs.map(pc=>{if(!Array.isArray(pc)||pc.length!==4||!pc.every(isPt))throw err("invalid cubic piece");return pc.map(arr3);});
      r.knots=Array.from(kn);
      for(let i=0;i<r.pieces.length;i++){
        if(!(r.knots[i+1]>r.knots[i]&&Number.isFinite(r.knots[i+1])))throw err("non-increasing knots");
        if(i&&!samePt(r.pieces[i-1][3],r.pieces[i][0]))throw err("pieces must share exact endpoint coordinates");
      }
      if(!samePt(r[0],r.pieces[0][0])||!samePt(r[3],r.pieces.at(-1)[3]))throw err("piece endpoints disagree with logical side");
    }
    return r;
  }
  function unitTan(e,u){const v=t.tangentVector(e,u),l=Math.hypot(...v);return l?v.map(x=>x/l):[0,0,0];}
  function isFlatConvex(edges){
    if(edges.length<3)return false;
    const p0=edges[0][0],sc=Math.max(1,...edges.map(e=>dist(e[0],e[3])));
    let nrm=null,nl=0;
    for(let i=1;i<edges.length-1&&!nrm;i++){
      const a=edges[i][0].map((v,k)=>v-p0[k]),b=edges[i+1][0].map((v,k)=>v-p0[k]),cr=cross(a,b),l=Math.hypot(...cr);
      if(l>1e-14){nrm=cr;nl=l;}
    }
    if(!nrm)return false;
    for(const e of edges){
      const d=e[3].map((v,k)=>v-e[0][k]),dl=Math.hypot(...d);
      for(const pt of e.pieces?e.pieces.flat():e){
        if(Math.abs(dot(nrm,pt.map((v,k)=>v-p0[k])))>1e-12*nl*sc)return false;
        if(Math.hypot(...cross(d,pt.map((v,k)=>v-e[0][k])))>1e-12*dl*sc)return false;
      }
    }
    let sgn=0;
    for(let i=0;i<edges.length;i++){
      const a=edges[i][0],b=edges[(i+1)%edges.length][0],c=edges[(i+2)%edges.length][0];
      const v=dot(nrm,cross(b.map((x,k)=>x-a[k]),c.map((x,k)=>x-b[k])));
      if(Math.abs(v)<1e-20)return false;
      if(sgn){if(Math.sign(v)!==sgn)return false;}else sgn=Math.sign(v);
    }
    return true;
  }
  function getDomain(k){
    if(!algoNames[k])throw new RangeError("SurfaceBuilder: supported side count is 2, 3, 4 or 5");
    if(!domCache.has(k)){
      const d = k === 2 ? [[0, 0], [1, 0]] : k === 3 ?
        [[0, 0], [1, 0], [0, 1]] : k === 4 ? [[0, 0], [1, 0], [1, 1], [0, 1]] :
        Array.from({ length: k },
        (_, i) => [
          Math.cos(-Math.PI / 2 + 2 * Math.PI * i / k), Math.sin(-Math.PI / 2 + 2 * Math.PI * i / k)
        ]
      );
      domCache.set(k,Object.freeze(d.map(Object.freeze)));
    }
    return domCache.get(k);
  }
  function prepare(o,a={}){
    const t0=performance.now();
    if(!o||!Array.isArray(o.edges))throw err("prepare requires edges");
    const cfg=parseCfg(o,a),edges=o.edges.map(parseEdge),f=edges.length,dom=getDomain(f);
    for(let i=0;i<f;i++){
      const e=edges[i];
      if(!samePt(e[3],edges[(i+1)%f][0]))throw err("adjacent sides must use the same endpoint coordinates");
      if(!(dist(e[0],e[3])>1e-9))throw err("degenerate chord at side "+i);
    }
    const tApp=performance.now(),hasSamples=o.samples!==undefined;
    if(hasSamples&&(!Array.isArray(o.samples)||o.samples.length!==f))throw err("one sample array per logical side is required");
    const rawSides=edges.map((e,sideIdx)=>{
      const raw=hasSamples?o.samples[sideIdx]:(()=>{
        const sampPiece = pc => n.sampleSplineSegment({
            vertices: { a: pc[0], b: pc[3] },
            segments: {
              e: {
                a: "a", b: "b", ha: pc[1].map((v, k) => v - pc[0][k]),
                hb: pc[2].map((v, k) => v - pc[3][k]), soft: true
              }
            },
            approximation: { angle: cfg.angle }
          }, "e");
        if(!e.pieces)return sampPiece(e);
        const out=[];
        for(let pi=0;pi<e.pieces.length;pi++){
          const k0=e.knots[pi],dk=e.knots[pi+1]-k0,pts=sampPiece(e.pieces[pi]);
          for (let si = 0; si < pts.length; si++) {
            if (pi && si === 0) continue;
            const q = pts[si];
            out.push({
                ...q, t: si === pts.length - 1 ? e.knots[pi + 1] : k0 + dk * q.t, pieceIndex: pi,
                pieceT: q.t, junction: si === pts.length - 1 && pi < e.pieces.length - 1
              });
          }
        }
        return out;
      })();
      if(!Array.isArray(raw)||raw.length<2)throw err("each side requires both endpoint samples");
      const list=raw.map((q,j)=>{
        if(!q||typeof q!=="object")throw err("invalid sample "+sideIdx+":"+j);
        const u=q.bezierT??q.t,p=q.position??q.p;
        if(!Number.isFinite(u)||u<0||u>1||!isPt(p))throw err("sample requires native t and finite position ("+sideIdx+":"+j+")");
        const key=q.key??null;
        if (key !== null && typeof key !== "string" && !(Number.isSafeInteger(key) && key >= 0))
          throw err("boundary keys must be strings or non-negative safe integers");
        const et=q.exactTangent??q.tangent;if(et!==undefined&&!isPt(et))throw err("invalid sample tangent");
        return {...q,t:u,position:arr3(p),exactTangent:et?arr3(et):null,key};
      });
      if(list[0].t!==0||list.at(-1).t!==1)throw err("sample parameters must include exact 0 and 1");
      if(!samePt(list[0].position,e[0])||!samePt(list.at(-1).position,e[3]))throw err("sample endpoints disagree with curve endpoints");
      for(let j=0;j<list.length;j++){
        if (j && (!(list[j].t > list[j - 1].t) || dist(list[j].position, list[j - 1].position) === 0))
          throw err("samples must be strictly ordered and spatially distinct");
        if(!list[j].exactTangent)list[j].exactTangent=unitTan(e,list[j].t);
      }
      if (e.pieces)
        for (const kn of e.knots.slice(1, -1))
        if (!list.some(q => Math.abs(q.t - kn) < 1e-12))
        throw err("missing original piece-junction sample; builder will not insert it");
      return list;
    });
    for(let i=0;i<f;i++){
      const a=rawSides[i].at(-1),b=rawSides[(i+1)%f][0];
      if(a.key!==null&&b.key!==null&&a.key!==b.key)throw err("conflicting keys at a shared corner");
      if(a.key===null)a.key=b.key;if(b.key===null)b.key=a.key;
    }
    const appMs=hasSamples?0:performance.now()-tApp;
    const sides=[],ids=[],bUV=[],bPos=[],bKeys=[];
    for(let k=0;k<f;k++){
      let sAcc=0;const src=rawSides[k],list=[],idList=[];
      for(let i=0;i<src.length;i++){
        if(i)sAcc+=dist(src[i].position,src[i-1].position);
        list.push({...src[i],t:src[i].t,bezierT:src[i].t,p:src[i].position.slice(),s:sAcc});
      }
      if(!(sAcc>0))throw err("degenerate perimeter side");
      if(f!==4)for(let i=0;i<list.length;i++)list[i].t=i===list.length-1?1:list[i].s/sAcc;
      for(let i=0;i<list.length-1;i++){
        idList.push(bUV.length/2);
        const o=list[i].t;
        if(f===2)bUV.push(k?1-o:o,(k?1:-1)*o*(1-o));
        else bUV.push(dom[k][0]+(dom[(k+1)%f][0]-dom[k][0])*o,dom[k][1]+(dom[(k+1)%f][1]-dom[k][1])*o);
        bPos.push(list[i].p[0],list[i].p[1],list[i].p[2]);
        bKeys.push(list[i].key);
      }
      sides.push(list);ids.push(idList);
    }
    for(let k=0;k<f;k++)ids[k].push(ids[(k+1)%f][0]);
    cfg.counts=sides.map(s=>s.length-1);cfg.n=f;
    if(bKeys.length>cfg.maxVertices)throw err("perimeter exceeds vertex budget");
    const seenKeys = new Set;
    for (const k of bKeys)
      if (k !== null) {
      if (seenKeys.has(k))
        throw err("one boundary key refers to multiple points within a cell");
      seenKeys.add(k);
    }
    const tKern=performance.now();
    const kernel=t.make(edges,{...(f!==4?{arcMaps:sides}:{}),interactive:o.preview===true});
    const toDigonUV=(x,y)=>{const u=clamp(x,0,1),s=u*(1-u);return [u,s>1e-12?clamp(0.5+y/(2*s),0,1):0.5];};
    let posCalls=0,diffCalls=0;
    const surface={
      evaluate(u,v){posCalls++;if(f===2){const [uu,vv]=toDigonUV(u,v);return kernel.evaluate(uu,vv);}return kernel.evaluate(u,v);},
      evaluateInto(u, v, out) {
        posCalls++;
        if (f === 2) {
          const [uu, vv] = toDigonUV(u, v);
          return kernel.evaluateInto(uu, vv, out);
        }
        return kernel.evaluateInto(u, v, out);
      },
      differential(u,v){diffCalls++;if(f===2){const [uu,vv]=toDigonUV(u,v);return kernel.differential(uu,vv);}return kernel.differential(u,v);},
      parametricDifferential(u,v){diffCalls++;return kernel.differential(u,v);},
      counts:()=>({position:posCalls,differential:diffCalls}),reset(){posCalls=diffCalls=0;},kernel
    };
    const area = f === 2 ? Math.abs(bUV.reduce((acc, v, i) =>
          i % 2 ? acc : acc + v * bUV[(i + 3) % bUV.length] - bUV[i + 1] * bUV[(i + 2) % bUV.length], 0)) / 2 :
      f === 3 ? 0.5 : f === 4 ? 1 : f * Math.sin(2 * Math.PI / f) / 2;
    const flat=isFlatConvex(edges)&&sides.every((s,k)=>{
      const e=edges[k],d=e[3].map((v,j)=>v-e[0][j]);let prev=-Infinity;
      return s.every(q=>{const pr=dot(q.p.map((v,j)=>v-e[0][j]),d),ok=pr>prev;prev=pr;return ok;});
    });
    const Z={
      n:f,cfg,edges,rawSides,sides,ids,uv:Float64Array.from(bUV),positions:Float64Array.from(bPos),
      boundaryKeys:bKeys,domain:dom,area,surface,flat,
      parameterization:f===2?"digon-arc-length-lens":f===4?"bezier":"polyline-arc-length",
      approximationMs:appMs,kernelMs:performance.now()-tKern,prepareMs:performance.now()-t0,suppliedSamples:hasSamples
    };
    preparedSet.add(Z);return Z;
  }
  function earClipFlat(Z){
    const n=Z.uv.length/2,s=Z.uv,a=Array.from({length:n},(_,i)=>i);
    const cr=(i,j,k)=>(s[2*j]-s[2*i])*(s[2*k+1]-s[2*i+1])-(s[2*j+1]-s[2*i+1])*(s[2*k]-s[2*i]);
    const tris=[];
    while(a.length>3){
      let clipped=false;
      for(let i=0;i<a.length;i++){
        const p=a[(i+a.length-1)%a.length],c=a[i],nx=a[(i+1)%a.length];
        if(!(cr(p,c,nx)>1e-20))continue;
        let blocked=false;
        for(const q of a)if(q!==p&&q!==c&&q!==nx&&cr(p,c,q)>=-1e-18&&cr(c,nx,q)>=-1e-18&&cr(nx,p,q)>=-1e-18){blocked=true;break;}
        if(!blocked){tris.push(p,c,nx);a.splice(i,1);clipped=true;break;}
      }
      if(!clipped)throw err("flat perimeter could not be triangulated without losing samples");
    }
    tris.push(a[0],a[1],a[2]);
    return {
      uv: Float64Array.from(Z.uv),
      positions: Float64Array.from(Z.positions),
      indices: Uint32Array.from(tris),
      method: "flat-preserved-boundary",
      limited: false
    };
  }
  function tessellate(Z){
    const t0=performance.now(),f=Z.n,B=Z.uv.length/2,counts=Z.cfg.counts,maxV=Z.cfg.maxVertices;
    const thetaMax=Math.max(1,Math.min(180,Z.cfg.angle))*Math.PI/180;
    const kernel=Z.surface.kernel,tmp=new Float64Array(3);
    let out;
    if(Z.flat){
      if (B === 3)
        out = {
        uv: Float64Array.from(Z.uv), positions: Float64Array.from(Z.positions),
        indices: Uint32Array.of(0, 1, 2), method: "flat-single", limited: false
      };
      else if (B === 4)
        out = {
        uv: Float64Array.from(Z.uv), positions: Float64Array.from(Z.positions),
        indices: Uint32Array.of(0, 1, 2, 0, 2, 3), method: "flat-quad", limited: false
      };
      else out=earClipFlat(Z);
    }else if(f===4){
      const P=6,G=new Float64Array(3*(P+1)*(P+1));
      for(let j=0;j<=P;j++)for(let i=0;i<=P;i++){kernel.evaluateInto(i/P,j/P,tmp);const o=3*(j*(P+1)+i);G[o]=tmp[0];G[o+1]=tmp[1];G[o+2]=tmp[2];}
      const qN=new Float64Array(3*P*P);
      for(let j=0;j<P;j++)for(let i=0;i<P;i++){
        const a=3*(j*(P+1)+i),b=a+3,c=3*((j+1)*(P+1)+i+1),d=c-3;
        const d1x=G[c]-G[a],d1y=G[c+1]-G[a+1],d1z=G[c+2]-G[a+2],d2x=G[d]-G[b],d2y=G[d+1]-G[b+1],d2z=G[d+2]-G[b+2];
        const nx=d1y*d2z-d1z*d2y,ny=d1z*d2x-d1x*d2z,nz=d1x*d2y-d1y*d2x,l=Math.hypot(nx,ny,nz)||1,o=3*(j*P+i);
        qN[o]=nx/l;qN[o+1]=ny/l;qN[o+2]=nz/l;
      }
      const turnU=new Float64Array(P),turnV=new Float64Array(P),lenU=new Float64Array(P),lenV=new Float64Array(P);
      for(let j=0;j<=P;j++)for(let i=0;i<P;i++){
        const a=3*(j*(P+1)+i),b=a+3;lenU[i]+=Math.hypot(G[b]-G[a],G[b+1]-G[a+1],G[b+2]-G[a+2])/(P+1);
        if (i > 0) {
          const p = a - 3, ang = vecAngle(G[a] - G[p], G[a + 1] - G[p + 1], G[a + 2] - G[p + 2],
            G[b] - G[a],
            G[b + 1] - G[a + 1],
            G[b + 2] - G[a + 2]
          );
          turnU[i - 1] = Math.max(turnU[i - 1], 0.5 * ang);
          turnU[i] = Math.max(turnU[i], 0.5 * ang);
        }
      }
      for(let i=0;i<=P;i++)for(let j=0;j<P;j++){
        const a=3*(j*(P+1)+i),b=3*((j+1)*(P+1)+i);lenV[j]+=Math.hypot(G[b]-G[a],G[b+1]-G[a+1],G[b+2]-G[a+2])/(P+1);
        if (j > 0) {
          const p = 3 * ((j - 1) * (P + 1) + i),
            ang = vecAngle(G[a] - G[p], G[a + 1] - G[p + 1], G[a + 2] - G[p + 2], G[b] - G[a],
            G[b + 1] - G[a + 1],
            G[b + 2] - G[a + 2]
          );
          turnV[j - 1] = Math.max(turnV[j - 1], 0.5 * ang);
          turnV[j] = Math.max(turnV[j], 0.5 * ang);
        }
      }
      for (let j = 0; j < P; j++)
        for (let i = 0; i < P - 1; i++) {
        const a = 3 * (j * P + i), b = a + 3, ang = vecAngle(qN[a], qN[a + 1], qN[a + 2], qN[b], qN[b + 1],
          qN[b + 2]
        );
        turnU[i] = Math.max(turnU[i], (i === 0 ? 1 : 0.5) * ang);
        turnU[i + 1] = Math.max(turnU[i + 1], (i + 1 === P - 1 ? 1 : 0.5) * ang);
      }
      for (let i = 0; i < P; i++)
        for (let j = 0; j < P - 1; j++) {
        const a = 3 * (j * P + i), b = 3 * ((j + 1) * P + i), ang =
          vecAngle(qN[a], qN[a + 1], qN[a + 2], qN[b], qN[b + 1], qN[b + 2]);
        turnV[j] = Math.max(turnV[j], (j === 0 ? 1 : 0.5) * ang);
        turnV[j + 1] = Math.max(turnV[j + 1], (j + 1 === P - 1 ? 1 : 0.5) * ang);
      }
      let sumTU=0,sumTV=0,sumLU=0,sumLV=0;const cdfU=new Float64Array(P+1),cdfV=new Float64Array(P+1);
      for(let i=0;i<P;i++){sumTU+=turnU[i];sumTV+=turnV[i];sumLU+=lenU[i];sumLV+=lenV[i];}
      for (let i = 0; i < P; i++) {
        cdfU[i + 1] = cdfU[i] + 0.7 * (turnU[i] / (sumTU || 1)) + 0.3 * (lenU[i] / (sumLU || 1));
        cdfV[i + 1] = cdfV[i] + 0.7 * (turnV[i] / (sumTV || 1)) + 0.3 * (lenV[i] / (sumLV || 1));
      }
      const Mu=Math.min(128,Math.max(1,Math.ceil(sumTU*1.15/thetaMax))),Mv=Math.min(128,Math.max(1,Math.ceil(sumTV*1.15/thetaMax)));
      const tB = Z.sides[0].map(q => q.t), tR = Z.sides[1].map(q => q.t),
        tT = Z.sides[2].slice().reverse().map(q => 1 - q.t),
        tL = Z.sides[3].slice().reverse().map(q => 1 - q.t);
      const stepU=sumLU/Math.max(1,counts[0],counts[2]),stepV=sumLV/Math.max(1,counts[1],counts[3]);
      const aniso=Math.max(stepU/(stepV||1e-12),stepV/(stepU||1e-12)),budget=Math.max(0,maxV-B);
      if(counts[1]===1&&counts[3]===1&&Mv<=1&&Mu<=Math.max(counts[0],counts[2])){
        const tris=[];stitchStripParam(Z.ids[0],tB,Z.ids[2].slice().reverse(),tT,(a,b,c)=>tris.push(a,b,c));
        out={uv:Float64Array.from(Z.uv),positions:Float64Array.from(Z.positions),indices:Uint32Array.from(tris),method:"strip-u",limited:false};
      }else if(counts[0]===1&&counts[2]===1&&Mu<=1&&Mv<=Math.max(counts[1],counts[3])){
        const tris=[];stitchStripParam(Z.ids[1],tR,Z.ids[3].slice().reverse(),tL,(a,b,c)=>tris.push(a,b,c));
        out={uv:Float64Array.from(Z.uv),positions:Float64Array.from(Z.positions),indices:Uint32Array.from(tris),method:"strip-v",limited:false};
      }else if(counts[0]===counts[2]&&counts[1]===counts[3]&&counts[0]>=Mu&&counts[1]>=Mv&&(counts[0]-1)*(counts[1]-1)<=budget){
        const nx=counts[0],ny=counts[1],V=B+(nx-1)*(ny-1);
        const uv=new Float64Array(2*V),pos=new Float64Array(3*V);uv.set(Z.uv);pos.set(Z.positions);
        let vId=B;
        for(let j=1;j<ny;j++)for(let i=1;i<nx;i++){
          const o=tB[i],a=tL[j],di=tT[i]-o,dj=tR[j]-a,u=(o+di*a)/(1-di*dj),v=a+dj*u;
          uv[2*vId]=u;uv[2*vId+1]=v;kernel.evaluateInto(u,v,tmp);pos[3*vId]=tmp[0];pos[3*vId+1]=tmp[1];pos[3*vId+2]=tmp[2];vId++;
        }
        const gId=(i,j)=>j===0?Z.ids[0][i]:i===nx?Z.ids[1][j]:j===ny?Z.ids[2][nx-i]:i===0?Z.ids[3][ny-j]:B+(j-1)*(nx-1)+i-1;
        const indices=new Uint32Array(6*nx*ny);let at=0;
        const d2=(u,v)=>{const dx=pos[3*u]-pos[3*v],dy=pos[3*u+1]-pos[3*v+1],dz=pos[3*u+2]-pos[3*v+2];return dx*dx+dy*dy+dz*dz;};
        for(let j=0;j<ny;j++)for(let i=0;i<nx;i++){
          const a=gId(i,j),b=gId(i+1,j),c=gId(i+1,j+1),d=gId(i,j+1);
          if(d2(a,c)<=d2(b,d)){indices[at++]=a;indices[at++]=b;indices[at++]=c;indices[at++]=a;indices[at++]=c;indices[at++]=d;}
          else{indices[at++]=a;indices[at++]=b;indices[at++]=d;indices[at++]=b;indices[at++]=c;indices[at++]=d;}
        }
        optimizeInteriorFlips(pos,uv,indices,B,4);
        out={uv,positions:pos,indices,method:"matched-grid",limited:false};
    } else if (aniso > 2.5 && ((stepU >= stepV && (Math.max(counts[0], counts[2]) >= Mu ||
              (Math.max(counts[0], counts[2]) >= 2 && Mu <= 2 * Math.max(counts[0], counts[2])))) ||
          (stepV > stepU && (Math.max(counts[1], counts[3]) >= Mv || (Math.max(counts[1], counts[3]) >= 2 &&
                Mv <= 2 * Math.max(counts[1], counts[3])))))) {
        const sweepU=stepU>=stepV&&(Math.max(counts[0],counts[2])>=Mu||(Math.max(counts[0],counts[2])>=2&&Mu<=2*Math.max(counts[0],counts[2])));
        const uvArr=Array.from(Z.uv),posArr=Array.from(Z.positions),tris=[],emit=(a,b,c)=>tris.push(a,b,c);
        const addPt=(u,v)=>{const id=uvArr.length/2;uvArr.push(u,v);kernel.evaluateInto(u,v,tmp);posArr.push(tmp[0],tmp[1],tmp[2]);return id;};
        let limited=false;
        if(sweepU){
          const topIds=Z.ids[2].slice().reverse(),leftIds=Z.ids[3].slice().reverse(),rightIds=Z.ids[1];
          const pairs=pairRails(tB,tT),M=pairs.length-1,maxPerRail=M>1?Math.max(2,Math.floor(budget/(M-1))+1):128,rails=[];
          for(let k=0;k<=M;k++){
            const {iA:i0,iB:i2}=pairs[k];
            if(k===0)rails.push({vIds:leftIds,vParams:tL,i0,i2});
            else if(k===M)rails.push({vIds:rightIds,vParams:tR,i0,i2});
            else{
              const u0=tB[i0],u1=tT[i2],uAvg=0.5*(u0+u1),want=Math.min(128,Math.max(2,Mv,Math.round(counts[3]+(counts[1]-counts[3])*uAvg)));
              const nv=Math.min(want,maxPerRail);if(nv<want)limited=true;
              const vIds=[Z.ids[0][i0]],vParams=[0];
              for (let j = 1; j < nv; j++) {
                const f = j / nv, vL = sampleMonotone(tL, f), vR = sampleMonotone(tR, f),
                  du = u1 - u0, dv = vR - vL, u = (u0 + du * vL) / (1 - du * dv),
                  v = vL + dv * u;
                vIds.push(addPt(u, v));
                vParams.push(v);
              }
              vIds.push(topIds[i2]);vParams.push(1);rails.push({vIds,vParams,i0,i2});
            }
          }
          for(let k=0;k<M;k++){
            const L = rails[k], R = rails[k + 1], sB = L.i0 === R.i0, sT = L.i2 === R.i2,
              rs = sB ? 1 : 0, ls = sB ? 1 : 0, re = sT ? R.vIds.length - 1 : R.vIds.length,
              le = sT ? L.vIds.length - 1 : L.vIds.length;
            if(sB)emit(L.vIds[0],R.vIds[1],L.vIds[1]);
            stitchStripParam(R.vIds.slice(rs,re),R.vParams.slice(rs,re),L.vIds.slice(ls,le),L.vParams.slice(ls,le),emit);
            if(sT)emit(R.vIds[re-1],R.vIds[re],L.vIds[le-1]);
          }
        }else{
          const leftIds=Z.ids[3].slice().reverse(),rightIds=Z.ids[1],topIds=Z.ids[2].slice().reverse();
          const pairs=pairRails(tL,tR),M=pairs.length-1,maxPerRail=M>1?Math.max(2,Math.floor(budget/(M-1))+1):128,rails=[];
          for(let k=0;k<=M;k++){
            const {iA:j0,iB:j1}=pairs[k];
            if(k===0)rails.push({uIds:Z.ids[0],uParams:tB,j0,j1});
            else if(k===M)rails.push({uIds:topIds,uParams:tT,j0,j1});
            else{
              const v0=tL[j0],v1=tR[j1],vAvg=0.5*(v0+v1),want=Math.min(128,Math.max(2,Mu,Math.round(counts[0]+(counts[2]-counts[0])*vAvg)));
              const nu=Math.min(want,maxPerRail);if(nu<want)limited=true;
              const uIds=[leftIds[j0]],uParams=[0];
              for (let i = 1; i < nu; i++) {
                const f = i / nu, uB = sampleMonotone(tB, f), uT = sampleMonotone(tT, f),
                  du = uT - uB, dv = v1 - v0, u = (uB + du * v0) / (1 - du * dv),
                  v = v0 + dv * u;
                uIds.push(addPt(u, v));
                uParams.push(u);
              }
              uIds.push(rightIds[j1]);uParams.push(1);rails.push({uIds,uParams,j0,j1});
            }
          }
          for(let k=0;k<M;k++){
            const Bot = rails[k], Top = rails[k + 1], sL = Bot.j0 === Top.j0,
              sR = Bot.j1 === Top.j1, bs = sL ? 1 : 0, ts = sL ? 1 : 0,
              be = sR ? Bot.uIds.length - 1 : Bot.uIds.length, te =
              sR ? Top.uIds.length - 1 : Top.uIds.length;
            if(sL)emit(Bot.uIds[0],Bot.uIds[1],Top.uIds[1]);
            stitchStripParam(Bot.uIds.slice(bs,be),Bot.uParams.slice(bs,be),Top.uIds.slice(ts,te),Top.uParams.slice(ts,te),emit);
            if(sR)emit(Bot.uIds[be-1],Bot.uIds[be],Top.uIds[te-1]);
          }
        }
        const uv=Float64Array.from(uvArr),pos=Float64Array.from(posArr),indices=Uint32Array.from(tris);
        optimizeInteriorFlips(pos,uv,indices,B,4);
        out={uv,positions:pos,indices,method:sweepU?"rail-sweep-u":"rail-sweep-v",limited};
      }else{
        let capU = Math.min(128, Math.max(2, Mu, Math.round(0.5 * (counts[0] + counts[2])))),
          capV = Math.min(128, Math.max(2, Mv, Math.round(0.5 * (counts[1] + counts[3])))),
          limited = false;
        while((capU-1)*(capV-1)>budget&&(capU>2||capV>2)){if(capU>=capV&&capU>2)capU--;else if(capV>2)capV--;limited=true;}
        const xs=distributeParams(cdfU,capU,tB,tT),ys=distributeParams(cdfV,capV,tL,tR);
        const ixC=capU-1,iyC=capV-1,V=B+ixC*iyC;
        const uv=new Float64Array(2*V),pos=new Float64Array(3*V);uv.set(Z.uv);pos.set(Z.positions);
        let vId=B;
        for(let j=0;j<iyC;j++)for(let i=0;i<ixC;i++){
          const u=xs[i+1],v=ys[j+1];uv[2*vId]=u;uv[2*vId+1]=v;kernel.evaluateInto(u,v,tmp);
          pos[3*vId]=tmp[0];pos[3*vId+1]=tmp[1];pos[3*vId+2]=tmp[2];vId++;
        }
        const tris=[],emit=(a,b,c)=>tris.push(a,b,c);
        const d2=(u,v)=>{const dx=pos[3*u]-pos[3*v],dy=pos[3*u+1]-pos[3*v+1],dz=pos[3*u+2]-pos[3*v+2];return dx*dx+dy*dy+dz*dz;};
        for(let j=0;j<iyC-1;j++)for(let i=0;i<ixC-1;i++){
          const a=B+j*ixC+i,b=a+1,c=b+ixC,d=a+ixC;
          if(d2(a,c)<=d2(b,d)){emit(a,b,c);emit(a,c,d);}else{emit(a,b,d);emit(b,c,d);}
        }
        const inB=Array.from({length:ixC},(_,i)=>B+i),inR=Array.from({length:iyC},(_,j)=>B+j*ixC+ixC-1);
        const inT=Array.from({length:ixC},(_,i)=>B+(iyC-1)*ixC+(ixC-1-i)),inL=Array.from({length:iyC},(_,j)=>B+(iyC-1-j)*ixC);
        stitchStripParam(Z.ids[0],Z.sides[0].map(q=>q.t),inB,inB.map(id=>uv[2*id]),emit);
        stitchStripParam(Z.ids[1],Z.sides[1].map(q=>q.t),inR,inR.map(id=>uv[2*id+1]),emit);
        stitchStripParam(Z.ids[2],Z.sides[2].map(q=>q.t),inT,inT.map(id=>1-uv[2*id]),emit);
        stitchStripParam(Z.ids[3],Z.sides[3].map(q=>q.t),inL,inL.map(id=>1-uv[2*id+1]),emit);
        const indices=Uint32Array.from(tris);optimizeInteriorFlips(pos,uv,indices,B,4);
        out={uv,positions:pos,indices,method:"coons-grid",limited};
      }
    }else if(f===3){
      const P=5,grid=[];
      for(let j=0;j<=P;j++){grid[j]=[];for(let i=0;i<=P-j;i++){kernel.evaluateInto(i/P,j/P,tmp);grid[j][i]=[tmp[0],tmp[1],tmp[2]];}}
      const turnSide=[0,0,0];
      for (let j = 0; j <= P; j++) {
        let s = 0;
        for (let i = 1; i < P - j; i++) {
          const a = grid[j][i - 1], b = grid[j][i], c = grid[j][i + 1];
          s += vecAngle(b[0] - a[0], b[1] - a[1], b[2] - a[2], c[0] - b[0], c[1] - b[1], c[2] - b[2]);
        }
        turnSide[0] = Math.max(turnSide[0], s);
      }
      for (let d = 2; d <= P; d++) {
        let s = 0;
        for (let j = 1; j < d; j++) {
          const i = d - j, a = grid[j - 1][i + 1], b = grid[j][i], c = grid[j + 1][i - 1];
          s += vecAngle(b[0] - a[0], b[1] - a[1], b[2] - a[2], c[0] - b[0], c[1] - b[1], c[2] - b[2]);
        }
        turnSide[1] = Math.max(turnSide[1], s);
      }
      for (let i = 0; i <= P; i++) {
        let s = 0;
        for (let j = 1; j < P - i; j++) {
          const a = grid[j - 1][i], b = grid[j][i], c = grid[j + 1][i];
          s += vecAngle(b[0] - a[0], b[1] - a[1], b[2] - a[2], c[0] - b[0], c[1] - b[1], c[2] - b[2]);
        }
        turnSide[2] = Math.max(turnSide[2], s);
      }
      const Mside=turnSide.map(s=>Math.min(96,Math.max(1,Math.ceil(s*1.15/thetaMax))));
      const M=Math.max(Mside[0],Mside[1],Mside[2]),matched=counts[0]===counts[1]&&counts[1]===counts[2];
      const budget=Math.max(0,maxV-B),tris=[],emit=(a,b,c)=>tris.push(a,b,c);
      let bestApex=0,bestScore=-1e18;
      for(let a=0;a<3;a++){
        const b=(a+1)%3,c=(a+2)%3,cR=counts[a],cBase=counts[b],cL=counts[c];
        const tR1=Z.sides[a][1]?.t??1,tL1=1-(Z.sides[c][cL-1]?.t??0);
        const cluster=Math.min(200,1/Math.max(0.01,Math.min(tR1,tL1)));
        const sc=(cR===cL?1000:0)+10*(cR+cL-cBase)+cluster;
        if(sc>bestScore){bestScore=sc;bestApex=a;}
      }
      const axA=bestApex,axB=(axA+1)%3,axC=(axA+2)%3;
      const tR=Z.sides[axA].map(q=>q.t),tL=Z.sides[axC].slice().reverse().map(q=>1-q.t),tBase=Z.sides[axB].map(q=>q.t);
      const polarPairs=[{iA:0,iB:0},...pairRails(tR.slice(1),tL.slice(1)).map(p=>({iA:p.iA+1,iB:p.iB+1}))];
      const Nrows=polarPairs.length-1,cBase=counts[axB];
      const usePolar=Nrows>=Math.max(Mside[axA],Mside[axC])&&cBase>=Mside[axB]-1;
      if(matched&&counts[0]===1&&M===1){
        emit(Z.ids[0][0],Z.ids[1][0],Z.ids[2][0]);
        out={uv:Float64Array.from(Z.uv),positions:Float64Array.from(Z.positions),indices:Uint32Array.from(tris),method:"tri-single",limited:false};
      }else if(M<=1&&counts.filter(c=>c===1).length===2){
        const curved=[0,1,2].find(k=>counts[k]>1),oppV=Z.ids[(curved+2)%3][0];
        for(let i=0;i<Z.ids[curved].length-1;i++)emit(Z.ids[curved][i],Z.ids[curved][i+1],oppV);
        out={uv:Float64Array.from(Z.uv),positions:Float64Array.from(Z.positions),indices:Uint32Array.from(tris),method:"tri-fan",limited:false};
      }else if(usePolar){
        const rightIds=Z.ids[axA],leftIds=Z.ids[axC].slice().reverse(),baseIds=Z.ids[axB];
        const rFracAt=k=>{const {iA:iR,iB:iL}=polarPairs[k];return Math.max(k/Nrows,0.5*(tR[iR]+tL[iL]));};
        const estInt=sc=>{let tot=0;for(let k=1;k<Nrows;k++)tot+=Math.max(1,Math.min(cBase,Math.round(rFracAt(k)*cBase*sc)))-1;return tot;};
        let sc=1,limited=false;
        if(estInt(1)>budget){
          let lo=0,hi=1;
          for(let it=0;it<16;it++){const mid=0.5*(lo+hi);estInt(mid)<=budget?lo=mid:hi=mid;}
          sc=lo;limited=true;
        }
        const uvArr=Array.from(Z.uv),posArr=Array.from(Z.positions),rows=[];
        for(let k=0;k<=Nrows;k++){
          if(k===0)rows.push({ids:[rightIds[0]],ts:[0.5],iR:0,iL:0});
          else if(k===Nrows)rows.push({ids:baseIds,ts:tBase,iR:counts[axA],iL:counts[axC]});
          else{
            const {iA:iR,iB:iL}=polarPairs[k],idR=rightIds[iR],idL=leftIds[iL];
            const uR=Z.uv[2*idR],vR=Z.uv[2*idR+1],uL=Z.uv[2*idL],vL=Z.uv[2*idL+1];
            const mk=Math.max(1,Math.min(cBase,Math.round(rFracAt(k)*cBase*sc)));
            const ids=[idR],ts=[0];
            for(let j=1;j<mk;j++){
              const s=j/mk,u=uR+(uL-uR)*s,v=vR+(vL-vR)*s,id=uvArr.length/2;
              uvArr.push(u,v);kernel.evaluateInto(u,v,tmp);posArr.push(tmp[0],tmp[1],tmp[2]);
              ids.push(id);ts.push(s);
            }
            ids.push(idL);ts.push(1);rows.push({ids,ts,iR,iL});
          }
        }
        for(let k=0;k<Nrows;k++){
          const R0=rows[k],R1=rows[k+1];
          if(k===0){const apex=R0.ids[0];for(let j=0;j<R1.ids.length-1;j++)emit(apex,R1.ids[j],R1.ids[j+1]);}
          else{
            const shR=R0.iR===R1.iR,shL=R0.iL===R1.iL;
            const a0=shR?1:0,a1=shL?R0.ids.length-1:R0.ids.length,b0=shR?1:0,b1=shL?R1.ids.length-1:R1.ids.length;
            if(shR)emit(R0.ids[0],R1.ids[1],R0.ids[1]);
            stitchStripParam(R1.ids.slice(b0,b1),R1.ts.slice(b0,b1),R0.ids.slice(a0,a1),R0.ts.slice(a0,a1),emit);
            if(shL)emit(R1.ids[b1-1],R1.ids[b1],R0.ids[a1-1]);
          }
        }
        const uv=Float64Array.from(uvArr),pos=Float64Array.from(posArr),indices=Uint32Array.from(tris);
        optimizeInteriorFlips(pos,uv,indices,B,4);
        out={uv,positions:pos,indices,method:matched?"tri-matched-lattice":"tri-polar-lattice",limited};
      }else{
        let K=Math.min(96,Math.max(2,M,Math.round((counts[0]+counts[1]+counts[2])/3))),limited=false;
        while(K>2&&((K-2)*(K-1))/2>budget){K--;limited=true;}
        if(K===2||budget<1){
          const V=B+1,uv=new Float64Array(2*V),pos=new Float64Array(3*V);uv.set(Z.uv);pos.set(Z.positions);
          uv[2*B]=1/3;uv[2*B+1]=1/3;kernel.evaluateInto(1/3,1/3,tmp);pos[3*B]=tmp[0];pos[3*B+1]=tmp[1];pos[3*B+2]=tmp[2];
          for(let k=0;k<3;k++)stitchStripParam(Z.ids[k],Z.sides[k].map(q=>q.t),[B],[0.5],emit);
          const indices=Uint32Array.from(tris);optimizeInteriorFlips(pos,uv,indices,B,4);
          out={uv,positions:pos,indices,method:"tri-lattice-stitch",limited};
        }else{
          const L=K-3,V=B+((L+1)*(L+2))/2,uv=new Float64Array(2*V),pos=new Float64Array(3*V);uv.set(Z.uv);pos.set(Z.positions);
          const rows=[];let vId=B;
          for(let j=0;j<=L;j++){
            const row=new Uint32Array(L-j+1);
            for (let i = 0; i <= L - j; i++) {
              const u = (i + 1) / K, v = (j + 1) / K;
              uv[2 * vId] = u;
              uv[2 * vId + 1] = v;
              kernel.evaluateInto(u, v, tmp);
              pos[3 * vId] = tmp[0];
              pos[3 * vId + 1] = tmp[1];
              pos[3 * vId + 2] = tmp[2];
              row[i] = vId++;
            }
            rows.push(row);
          }
          for (let j = 0; j < L; j++)
            for (let i = 0; i < L - j; i++) {
            emit(rows[j][i], rows[j][i + 1], rows[j + 1][i]);
            if (i + 1 < L - j) emit(rows[j][i + 1], rows[j + 1][i + 1], rows[j + 1][i]);
          }
          const tIn=L===0?[0.5]:Array.from({length:L+1},(_,i)=>(i+1)/(K-1));
          const in0=Array.from(rows[0]),in1=Array.from({length:L+1},(_,j)=>rows[j][L-j]),in2=Array.from({length:L+1},(_,j)=>rows[L-j][0]);
          stitchStripParam(Z.ids[0],Z.sides[0].map(q=>q.t),in0,tIn,emit);
          stitchStripParam(Z.ids[1],Z.sides[1].map(q=>q.t),in1,tIn,emit);
          stitchStripParam(Z.ids[2],Z.sides[2].map(q=>q.t),in2,tIn,emit);
          const indices=Uint32Array.from(tris);optimizeInteriorFlips(pos,uv,indices,B,4);
          out={uv,positions:pos,indices,method:"tri-lattice-stitch",limited};
        }
      }
    }else if(f===2){
      if(!(Z.area>0)||(counts[0]<2&&counts[1]<2))throw err("digon boundary approximation needs an interior sample on at least one side");
      const Pu=5,Pv=5,G=[];let sumTU=0,sumTV=0;
      for(let j=0;j<=Pv;j++){G[j]=[];for(let i=0;i<=Pu;i++){kernel.evaluateInto(i/Pu,j/Pv,tmp);G[j][i]=[tmp[0],tmp[1],tmp[2]];}}
      for (let j = 0; j <= Pv; j++) {
        let s = 0;
        for (let i = 1; i < Pu; i++) {
          const a = G[j][i - 1], b = G[j][i], c = G[j][i + 1];
          s += vecAngle(b[0] - a[0], b[1] - a[1], b[2] - a[2], c[0] - b[0], c[1] - b[1], c[2] - b[2]);
        }
        sumTU = Math.max(sumTU, s);
      }
      for (let i = 1; i < Pu; i++) {
        let s = 0;
        for (let j = 1; j < Pv; j++) {
          const a = G[j - 1][i], b = G[j][i], c = G[j + 1][i];
          s += vecAngle(b[0] - a[0], b[1] - a[1], b[2] - a[2], c[0] - b[0], c[1] - b[1], c[2] - b[2]);
        }
        sumTV = Math.max(sumTV, s);
      }
      let Mv = Math.min(64, Math.max(1, Math.ceil(sumTV * 1.15 / thetaMax))),
        nu = Math.min(128,
        Math.max(2, Math.ceil(sumTU * 1.15 / thetaMax), Math.round(0.5 * (counts[0] + counts[1])))
      ), limited = false;
      const budget=Math.max(0,maxV-B);
      while(Mv>1&&(Mv-1)*(nu-1)>budget){if(nu>Mv&&nu>2)nu--;else Mv--;limited=true;}
      const t0=Z.sides[0].map(q=>q.t),rev1=Z.ids[1].slice().reverse(),t1=Z.sides[1].slice().reverse().map(q=>1-q.t);
      const uvArr=Array.from(Z.uv),posArr=Array.from(Z.positions),tris=[],emit=(a,b,c)=>tris.push(a,b,c);
      const rows=[{vIds:Z.ids[0],uParams:t0}];
      if(Mv>=2){
        for(let j=1;j<Mv;j++){
          const v=j/Mv,vIds=[Z.ids[0][0]],uParams=[0];
          for(let i=1;i<nu;i++){
            const frac=i/nu,u=sampleMonotone(t0,frac)*(1-v)+sampleMonotone(t1,frac)*v,id=uvArr.length/2;
            uvArr.push(u,(2*v-1)*u*(1-u));kernel.evaluateInto(u,v,tmp);posArr.push(tmp[0],tmp[1],tmp[2]);
            vIds.push(id);uParams.push(u);
          }
          vIds.push(Z.ids[0][counts[0]]);uParams.push(1);rows.push({vIds,uParams});
        }
      }
      rows.push({vIds:rev1,uParams:t1});
      for(let r=0;r<rows.length-1;r++){
        const A=rows[r],B2=rows[r+1];
        if(A.vIds.length===2&&B2.vIds.length>2){
          const v0=A.vIds[0],v1=A.vIds[1];
          for(let j=B2.vIds.length-2;j>=1;j--)emit(v0,j===B2.vIds.length-2?v1:B2.vIds[j+1],B2.vIds[j]);
        }else if(B2.vIds.length===2&&A.vIds.length>2){
          const v1=B2.vIds[1];
          for(let i=0;i<A.vIds.length-2;i++)emit(A.vIds[i],A.vIds[i+1],v1);
        }else{
          emit(A.vIds[0],A.vIds[1],B2.vIds[1]);
          stitchStripParam(A.vIds.slice(1,-1),A.uParams.slice(1,-1),B2.vIds.slice(1,-1),B2.uParams.slice(1,-1),emit);
          emit(A.vIds[A.vIds.length-2],A.vIds[A.vIds.length-1],B2.vIds[B2.vIds.length-2]);
        }
      }
      const uv=Float64Array.from(uvArr),pos=Float64Array.from(posArr),indices=Uint32Array.from(tris);
      optimizeInteriorFlips(pos,uv,indices,B,4);
      out={uv,positions:pos,indices,method:Mv>=2?"digon-grid":"digon-strip",limited};
    }else if(f===5){
      const dom=Z.domain,ctr=kernel.evaluate(0,0);let maxRad=0;
      for(let s=0;s<5;s++){
        const A=dom[s],Bp=dom[(s+1)%5];
        for(const [tx,ty] of [[0.5*(A[0]+Bp[0]),0.5*(A[1]+Bp[1])],[A[0],A[1]]]){
          const pts=[ctr];for(let r=1;r<=4;r++)pts.push(kernel.evaluate(tx*r/4,ty*r/4));
          let tSum = 0;
          for (let r = 1; r < 4; r++)
            tSum += vecAngle(pts[r][0] - pts[r - 1][0], pts[r][1] - pts[r - 1][1],
            pts[r][2] - pts[r - 1][2],
            pts[r + 1][0] - pts[r][0],
            pts[r + 1][1] - pts[r][1],
            pts[r + 1][2] - pts[r][2]
          );
          maxRad=Math.max(maxRad,tSum);
        }
      }
      const avgS=counts.reduce((a,b)=>a+b,0)/5,budget=Math.max(1,maxV-B);
      let R=Math.min(48,Math.max(1,Math.ceil(maxRad*1.15/thetaMax),Math.round(avgS*0.75))),limited=false;
      while(R>1&&1+5*((R-1)*R)/2>budget){R--;limited=true;}
      const V=B+1+5*((R-1)*R)/2,uv=new Float64Array(2*V),pos=new Float64Array(3*V);uv.set(Z.uv);pos.set(Z.positions);
      uv[2*B]=0;uv[2*B+1]=0;pos[3*B]=ctr[0];pos[3*B+1]=ctr[1];pos[3*B+2]=ctr[2];
      const rings=[[B]];let vId=B+1;
      for(let r=1;r<R;r++){
        const frac=r/R,ring=[];
        for(let s=0;s<5;s++){
          const A=dom[s],Bp=dom[(s+1)%5];
          for(let i=0;i<r;i++){
            const tt=i/r,u=frac*(A[0]+(Bp[0]-A[0])*tt),v=frac*(A[1]+(Bp[1]-A[1])*tt);
            uv[2*vId]=u;uv[2*vId+1]=v;kernel.evaluateInto(u,v,tmp);pos[3*vId]=tmp[0];pos[3*vId+1]=tmp[1];pos[3*vId+2]=tmp[2];ring.push(vId++);
          }
        }
        rings.push(ring);
      }
      const tris=[],emit=(a,b,c)=>tris.push(a,b,c);
      if(R===1){for(let k=0;k<5;k++)stitchStripParam(Z.ids[k],Z.sides[k].map(q=>q.t),[B],[0.5],emit);}
      else{
        const r1=rings[1];for(let s=0;s<5;s++)emit(B,r1[s],r1[(s+1)%5]);
        for(let r=1;r<R-1;r++){
          const inn=rings[r],outR=rings[r+1];
          for(let s=0;s<5;s++){
            const iS = s * r, oS = s * (r + 1),
              inSeg = Array.from({ length: r + 1 }, (_, i) => inn[(iS + i) % inn.length]),
              outSeg = Array.from({ length: r + 2 }, (_, i) => outR[(oS + i) % outR.length]);
            for(let i=0;i<r;i++){emit(outSeg[i],outSeg[i+1],inSeg[i]);emit(outSeg[i+1],inSeg[i+1],inSeg[i]);}
            emit(outSeg[r],outSeg[r+1],inSeg[r]);
          }
        }
        const last=rings[R-1],seg=R-1,tIn=Array.from({length:seg+1},(_,i)=>i/seg);
        for(let s=0;s<5;s++){
          const inSeg=Array.from({length:seg+1},(_,i)=>last[(s*seg+i)%last.length]);
          stitchStripParam(Z.ids[s],Z.sides[s].map(q=>q.t),inSeg,tIn,emit);
        }
      }
      const indices=Uint32Array.from(tris);optimizeInteriorFlips(pos,uv,indices,B,4);
      out={uv,positions:pos,indices,method:"pent-lattice",limited};
    }
    const ms=performance.now()-t0;
    return {
      uv:out.uv,positions:out.positions,indices:out.indices,boundaryCount:B,vertexCount:out.positions.length/3,triangleCount:out.indices.length/3,
      meta: {
        algorithm: algoNames[f],
        method: out.method,
        angleMax: Z.cfg.angle,
        probeBudget: Z.cfg.probes,
        limited: !!out.limited,
        underresolved: false,
        qualityGuaranteed: false
      },
      boundaryKeys:Z.boundaryKeys.slice(),sideIndices:Z.ids.map(id=>Uint32Array.from(id)),
      boundary:Z.boundaryKeys.flatMap((k,i)=>k===null?[]:[[k,i]]),
      positionMs:0,timing:{analyzeMs:0,topologyMs:ms,positionMs:0,totalMs:ms}
    };
  }
  return {
    version:"2.0.0-rmf-hybrid",
    buildCell(cell,opts){
      const Z=prepare(cell,opts),mesh=tessellate(Z);
      return {
        ...mesh,
        prepared: Z,
        field: { n: Z.n, domain: Z.domain, probes: [] },
        timing: {
          ...mesh.timing, prepareMs: Z.prepareMs, approximationMs: Z.approximationMs, kernelMs: Z.kernelMs
        }
      };
    },
    SurfacePatch:t
  };
})();e.SurfaceBuilder=p,"undefined"!=typeof module&&module.exports&&(module.exports=p)}(t);const n=t.SurfaceBuilder;class r{
    constructor(e = 0, t = 0, n = 0) {
      this.x = e, this.y = t, this.z = n }
    set(e, t, n) {
      return this.x = e, this.y = t, this.z = n, this }
    fromArray(e, t = 0) {
      return this.set(e[t], e[t + 1], e[t + 2]) }
    toArray(e = [], t = 0) {
      return e[t] = this.x, e[t + 1] = this.y, e[t + 2] = this.z, e
    }
    clone() {
      return new r(this.x, this.y, this.z)
    }
    copy(e) {
      return this.set(e.x, e.y, e.z) }
    add(e) {
      return this.addScaledVector(e, 1) }
    sub(e) {
      return this.addScaledVector(e, -1) }
    addScaledVector(e, t) {
      return this.x += e.x * t, this.y += e.y * t, this.z += e.z * t, this
    }
    multiplyScalar(e) {
      return this.x *= e, this.y *= e, this.z *= e, this }
    negate() {
      return this.multiplyScalar(-1) }
    dot(e) {
      return this.x * e.x + this.y * e.y + this.z * e.z }
    crossVectors(e, t) {
      return this.set(e.y * t.z - e.z * t.y, e.z * t.x - e.x * t.z, e.x * t.y - e.y * t.x)
    }
    cross(e) {
      return this.crossVectors(this.clone(), e)
    }
    lengthSq() {
      return this.dot(this) }
    length() {
      return Math.hypot(this.x, this.y, this.z) }
    normalize() {
      return this.multiplyScalar(1 / (this.length() || 1))
    }
    distanceToSquared(e) {
      return (this.x - e.x) ** 2 + (this.y - e.y) ** 2 + (this.z - e.z) ** 2
    }
    distanceTo(e) {
      return Math.sqrt(this.distanceToSquared(e)) }
    lerp(e, t) {
      return this.x += (e.x - this.x) * t, this.y += (e.y - this.y) * t, this.z += (e.z - this.z) * t, this
    }
    applyQuaternion(e) {
      const t = this.x, n = this.y, r = this.z, s = 2 * (e.y * r - e.z * n), o = 2 * (e.z * t - e.x * r), a =
        2 * (e.x * n - e.y * t);
      return this.set(t + e.w * s + e.y * a - e.z * o, n + e.w * o + e.z * s - e.x * a,
        r + e.w * a + e.x * o - e.y * s
      )
    }
    applyAxisAngle(e, t) {
      return this.applyQuaternion((new s).setFromAxisAngle(e, t))
    }
    applyMatrix4(e) {
      const t = e.elements, n = this.x, r = this.y, s = this.z, o =
        1 / (t[3] * n + t[7] * r + t[11] * s + t[15])
      ;
      return this.set((t[0] * n + t[4] * r + t[8] * s + t[12]) * o,
        (t[1] * n + t[5] * r + t[9] * s + t[13]) * o,
        (t[2] * n + t[6] * r + t[10] * s + t[14]) * o
      )
    }
    transformDirection(e) {
      const t = e.elements, n = this.x, r = this.y, s = this.z
      ;
      return this.set(t[0] * n + t[4] * r + t[8] * s, t[1] * n + t[5] * r + t[9] * s,
        t[2] * n + t[6] * r + t[10] * s
      ).normalize()
    }
    setFromMatrixPosition(e) {
      return this.fromArray(e.elements, 12) }
  }
  class s {
    constructor(e = 0, t = 0, n = 0, r = 1) {
      this.set(e, t, n, r) }
    set(e, t, n, r) {
      return Object.assign(this, { x: e, y: t, z: n, w: r }), this
    }
    clone() {
      return new s(this.x, this.y, this.z, this.w) }
    copy(e) {
      return this.set(e.x, e.y, e.z, e.w) }
    normalize() {
      const e = Math.hypot(this.x, this.y, this.z, this.w) || 1
      ;
      return this.set(this.x / e, this.y / e, this.z / e, this.w / e)
    }
    setFromAxisAngle(e, t) {
      const n = Math.sin(t / 2);
      return this.set(e.x * n, e.y * n, e.z * n, Math.cos(t / 2))
    }
    setFromUnitVectors(e, t) {
      const n = e.dot(t) + 1
      ;
      return n < 1e-12 ? (Math.abs(e.x) > Math.abs(e.z) ? this.set(-e.y, e.x, 0, 0) : this.set(0, -e.z,
          e.y,
          0
        )).normalize() : this.set(e.y * t.z - e.z * t.y, e.z * t.x - e.x * t.z, e.x * t.y - e.y * t.x, n).normalize()
    }
    slerp(e, t) {
      let n = this.x * e.x + this.y * e.y + this.z * e.z + this.w * e.w, r = n < 0 ? -1 : 1;
      n = Math.abs(n);
      const s = Math.acos(Math.min(1, n)), o = Math.sin(s), a = o > 1e-6 ? Math.sin((1 - t) * s) / o : 1 - t,
        i = (o > 1e-6 ? Math.sin(t * s) / o : t) * r
      ;
      return this.set(a * this.x + i * e.x, a * this.y + i * e.y, a * this.z + i * e.z, a * this.w + i * e.w).normalize()
    }
    setFromRotationMatrix(e) {
      const t = e.elements, n = t[0] + t[5] + t[10];
      if (n > 0) {
        const e = .5 / Math.sqrt(n + 1)
        ;
        return this.set((t[6] - t[9]) * e, (t[8] - t[2]) * e, (t[1] - t[4]) * e, .25 / e)
      }
      const r = t[0] > t[5] && t[0] > t[10] ? 0 : t[5] > t[10] ? 1 : 2, s = (r + 1) % 3,
        o = (r + 2) % 3,
        a = 2 * Math.sqrt(1 + t[5 * r] - t[5 * s] - t[5 * o]), i = [0, 0, 0];
      return i[r] = a / 4,
      i[s] = (t[4 * s + r] + t[4 * r + s]) / a,
      i[o] = (t[4 * o + r] + t[4 * r + o]) / a,
      this.set(...i, (t[4 * s + o] - t[4 * o + s]) / a)
    }
  }
  class o {
    constructor() {
      this.elements = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1], this.isMatrix4 = !0
    }
    fromArray(e) {
      return this.elements = Array.from(e), this }
    clone() {
      return (new o).fromArray(this.elements)
    }
    makeBasis(e, t, n) {
      return this.elements = [...e.toArray(), 0, ...t.toArray(), 0, ...n.toArray(), 0, 0, 0, 0, 1], this
    }
    compose(e, t, n) {
      const s = new r(1, 0, 0).applyQuaternion(t).multiplyScalar(n.x),
        o = new r(0, 1, 0).applyQuaternion(t).multiplyScalar(n.y),
        a = new r(0, 0, 1).applyQuaternion(t).multiplyScalar(n.z);
      return this.makeBasis(s, o, a), e.toArray(this.elements, 12), this
    }
    determinant() {
      const e = this.elements;
      return e[0] * (e[5] * e[10] - e[6] * e[9]) - e[4] * (e[1] * e[10] - e[2] * e[9]) +
        e[8] * (e[1] * e[6] - e[2] * e[5])
    }
    invert() {
      const e = this.elements, t = this.determinant();
      if (!t) throw Error("Singular spline frame")
      ;
      const n = (new r).fromArray(e), s = (new r).fromArray(e, 4), o = (new r).fromArray(e, 8),
        a = (new r).fromArray(e, 12),
        i = (new r).crossVectors(s, o).multiplyScalar(1 / t),
        l = (new r).crossVectors(o, n).multiplyScalar(1 / t),
        c = (new r).crossVectors(n, s).multiplyScalar(1 / t)
;return this.elements=[i.x,l.x,c.x,0,i.y,l.y,c.y,0,i.z,l.z,c.z,0,-i.dot(a),-l.dot(a),-c.dot(a),1],this}decompose(e,t,n){e.setFromMatrixPosition(this)
      ;
      const s = this.elements, a = (new r).fromArray(s), i = (new r).fromArray(s, 4), l = (new r).fromArray(
        s,
        8
      );
      return n.set(a.length(), i.length(), l.length()),
      t.setFromRotationMatrix((new o).makeBasis(a.normalize(), i.normalize(), l.normalize())),
      this
    }
  }
  const a = r, i = s, l = (e, t, n) => Math.max(t, Math.min(n, e));
  function c(e) {
    return e?.isMatrix4 ? e.clone() : (new o).fromArray(e || (new o).elements)
  }
  function u(e, t) {
    const n = t.elements
    ;
    for (const n of Object.values(e.vertices))
      (new r).fromArray(n).applyMatrix4(t).toArray(n);
    for (const t of Object.values(e.segments))
      for (const e of [t.ha, t.hb]) {
      const t = e[0], r = e[1], s = e[2];
      e[0] = n[0] * t + n[4] * r + n[8] * s, e[1] = n[1] * t + n[5] * r + n[9] * s,
e[2]=n[2]*t+n[6]*r+n[10]*s}return e}
// Both the general cage resolver and ordered planar profiles use strict even-odd nesting.
function nestPlanarRegions(simple,children,eps){
  const contains=(outer,inner)=>inner.every(([x,y])=>{
    let inside=false;
    for(let i=0,j=outer.length-1;i<outer.length;j=i++){
      const [ax,ay]=outer[j],[bx,by]=outer[i],dx=bx-ax,dy=by-ay;
      if((ay>y)!==(by>y)&&x<dx*(y-by)/dy+bx)inside=!inside;
      const length2=dx*dx+dy*dy;
      const t=length2?Math.max(0,Math.min(1,((x-ax)*dx+(y-ay)*dy)/length2)):0;
      if(Math.hypot(x-ax-t*dx,y-ay-t*dy)<=eps)return false;
    }
    return inside;
  });
  // Sweep projected bounds along the longer axis. Keep the original loop order
  // for ties and for the holes passed to the cap triangulator.
  let minX=Infinity,minY=Infinity,maxX=-Infinity,maxY=-Infinity;
  const boxes=simple.map((region,order)=>{
    let left=Infinity,bottom=Infinity,right=-Infinity,top=-Infinity;
    for(const [x,y] of region.poly){
      left=Math.min(left,x);right=Math.max(right,x);
      bottom=Math.min(bottom,y);top=Math.max(top,y);
    }
    minX=Math.min(minX,left);maxX=Math.max(maxX,right);
    minY=Math.min(minY,bottom);maxY=Math.max(maxY,top);
    return {region,order,left,right,bottom,top};
  });
  const horizontal=maxX-minX>=maxY-minY,lo=horizontal?'left':'bottom',hi=horizontal?'right':'top';
  boxes.sort((a,b)=>a[lo]-b[lo]||b.region.area-a.region.area);
  const active=[];
  for(const box of boxes){
    const {region}=box;
    let best=null,count=0;
    for(const other of active){
      if(other[hi]<box[lo])continue;
      active[count++]=other;
      const candidate=other.region;
      if(other.left>box.left||other.right<box.right||other.top<box.top||other.bottom>box.bottom||
        candidate.component===region.component||candidate.area<=region.area||
        best&&(candidate.area>best.region.area||candidate.area===best.region.area&&other.order>best.order))continue;
      if(contains(candidate.poly,region.poly))best=other;
    }
    active.length=count;active.push(box);
    if(best)region.parentRegion=best.region;
  }
  for(const region of simple)if(region.parentRegion){
    let list=children.get(region.parentRegion);
    if(!list)children.set(region.parentRegion,list=[]);
    list.push(region);
  }
}
function f(t,n){
    const
      s = (e, t) => [e[0] + t[0], e[1] + t[1], e[2] + t[2]],
      o = (e, t) => [e[0] - t[0], e[1] - t[1], e[2] - t[2]], a = (e, t) =>
      [e[0] * t, e[1] * t, e[2] * t],
      i = (e, t) => e[0] * t[0] + e[1] * t[1] + e[2] * t[2],
      l = (e, t) => [e[1] * t[2] - e[2] * t[1], e[2] * t[0] - e[0] * t[2], e[0] * t[1] - e[1] * t[0]],
      c = e => Math.hypot(e[0], e[1], e[2]), u = e => {
const t=c(e);return t>1e-12?a(e,1/t):[0,0,0]},h=e=>Math.max(0,Math.min(1,e));function f(e,t){const n=1-t,r=n*n,s=t*t
      ;
      return [
        n * r * e[0][0] + 3 * r * t * e[1][0] + 3 * n * s * e[2][0] + s * t * e[3][0],
        n * r * e[0][1] + 3 * r * t * e[1][1] + 3 * n * s * e[2][1] + s * t * e[3][1],
        n * r * e[0][2] + 3 * r * t * e[1][2] + 3 * n * s * e[2][2] + s * t * e[3][2]
      ]
    }
    function d(e, t) {
      const n = 1 - t
      ;
      return [
        3 * n * n * (e[1][0] - e[0][0]) + 6 * n * t * (e[2][0] - e[1][0]) + 3 * t * t * (e[3][0] - e[2][0]),
        3 * n * n * (e[1][1] - e[0][1]) + 6 * n * t * (e[2][1] - e[1][1]) + 3 * t * t * (e[3][1] - e[2][1]),
        3 * n * n * (e[1][2] - e[0][2]) + 6 * n * t * (e[2][2] - e[1][2]) + 3 * t * t * (e[3][2] - e[2][2])
      ]
    }
    function p(e, t) {
      const n = e.segments[t], r = n && e.vertices[n.a], o = n && e.vertices[n.b];
      return n && r && o ? [r.slice(), s(r, n.ha || [0, 0, 0]), s(o, n.hb || [0, 0, 0]), o.slice()] : null
    }
    function m(e, t) {
      let n = d(e, t);
      if (c(n) > 1e-10) return u(n);
      const r = t < .5 ? 1e-4 : -1e-4
      ;
      return n = o(f(e, h(t + r)), f(e, h(t - r))), u(n)
    }
    function g(e, t) {
      const n = c(e), r = c(t);
      return n < 1e-12 || r < 1e-12 ? 0 : Math.atan2(c(l(e, t)), i(e, t))
    }
    function M(e, t, n, r, s) {
      const o = function(e, t, n, r, s) {
        const o = r.get(t);
        if (o) return o;
        if (s) {
          const e = s(t) || []
          ;
          if (e.length >= 2) {
            const n = e.map((t, n) => ({
                  ...t,
                  t: Number.isFinite(t.bezierT ?? t.t) ? t.bezierT ?? t.t : n / (e.length - 1),
                  p: (t.position || t.p).slice(),
                  tangent: (t.exactTangent || t.tangent || [0, 0, 0]).slice(),
                  index: n,
                  precisionLimited: !!t.precisionLimited
                }))
;return r.set(t,n),n}}
        const a=p(e,t);
        if(!a)return [];
        const b=splineBreaks(e,t,{angle:n},a).map(({t,stationary,precisionLimited},index)=>({
          t,p:f(a,t),tangent:m(a,t),index,stationary,precisionLimited
        }));
        return r.set(t, b), b
      }(e, String(t.edge), n, r, s);
      return t.reversed ? o.slice().reverse().map(e => ({
      ...e, t: 1 - e.t, bezierT: 1 - e.t, p: e.p.slice(), tangent: a(e.tangent, -1),
      ...e.exactTangent ? { exactTangent: a(e.exactTangent, -1) }: {}, index: e.index })) :
  o.map(e => ({ ...e, p: e.p.slice(), tangent: e.tangent.slice() }))
}
function b(e) {
const t = [0];
let n = 0
      ;
      for (let r = 1; r < e.length; r++) n += c(o(e[r].p, e[r - 1].p)), t.push(n);
      return t.map(t => n > 1e-12 ? t / n : t / Math.max(1, e.length - 1))
    }
    function orientSurface(e, t, n, flips = null, faceGroups = null) {
      const origin = e.slice(0, 3), r = e.length / 3, s = t.length / 3,
        o = Uint32Array.from({ length: s }, (e, t) => t), a = new Map, c = new Float64Array(s),
        u = e => {
        for (; o[e] !== e;) o[e] = o[o[e]], e = o[e];
        return e
      };
      let h = 0, f = 0, d = 0, p = 0;
      for (let n = 0; n < s; n++) {
        const s = 3 * n, i = 3 * t[s], l = 3 * t[s + 1], m = 3 * t[s + 2], g = e[i],
          M = e[i + 1], b = e[i + 2], v = e[l], y = e[l + 1], x = e[l + 2], w = e[m],
          S = e[m + 1], A = e[m + 2], k = v - g, z = y - M, q = x - b, E = w - g,
          I = S - M, j = A - b;
        Math.hypot(z * j - q * I, q * E - k * j, k * I - z * E) < 1e-16 && p++;
        const ax = g - origin[0], ay = M - origin[1], az = b - origin[2], bx = v - origin[0],
          by = y - origin[1], bz = x - origin[2], cx = w - origin[0], cy = S - origin[1],
          cz = A - origin[2];
        c[n] = (ax * (by * cz - bz * cy) + ay * (bz * cx - bx * cz) + az * (bx * cy - by * cx)) / 6;
        for (let e = 0; e < 3; e++) {
          const i = t[s + e], l = t[s + (e + 1) % 3], c = Math.min(i, l) * r + Math.max(i, l), p =
            a.get(c);
          if (void 0 === p) a.set(c, s + e), h++;
          else if (p < 0) f++;
          else {
            h--, a.set(c, -1), t[p] === i && d++
          ;
          const e = u(n), r = u(Math.floor(p / 3));
          e !== r && (o[r] = e)
        }
      }
    }
    if (p || f || d || n && h) throw Error("Assembled surface is not conforming");
    const m = new Map;
    for (let n = 0; n < s; n++) {
      const r = u(n);
      let s = m.get(r);
      s || m.set(r,
        s = {
          faces: [], volume: 0, source: faceGroups?.[n] ?? 0, min: [1 / 0, 1 / 0, 1 / 0],
        max: [-1 / 0, -1 / 0, -1 / 0] }),
    s.faces.push(n),
    s.volume += c[n];
    for (let r = 0; r < 3; r++) {
      const o = 3 * t[3 * n + r];
      for (let t = 0; t < 3; t++)
        s.min[t] = Math.min(s.min[t], e[o + t]), s.max[t] = Math.max(s.max[t], e[o + t])
    }
  }
  function g(n, r) {
if(r.some((e,t)=>e<n.min[t]||e>n.max[t]))return!1;let s=0;const o=[1,.371390676354,.173205080757];for(const a of n.faces){
          const n = 3 * t[3 * a], c = 3 * t[3 * a + 1], u = 3 * t[3 * a + 2],
            h = [0, 1, 2].map(t => e[c + t] - e[n + t]), f = [0, 1, 2].map(t => e[u + t] - e[n + t]),
            d = l(o, f), p = i(h, d);
          if (Math.abs(p) < 1e-12) continue;
          const m = 1 / p, g = [0, 1, 2].map(t => r[t] - e[n + t]), M = i(g, d) * m;
          if (M < 0 || M > 1) continue
          ;
          const b = l(g, h), v = i(o, b) * m;
          v < 0 || M + v > 1 || i(f, b) * m > 1e-9 && s++
        }
        return s % 2 == 1
      }
      let M = 0;
      for (const r of m.values()) {
        let s = 0;
        if (n && m.size > 1) {
          const n = 3 * t[3 * r.faces[0]], o = e.slice(n, n + 3);
          for (const e of m.values()) e !== r && e.source === r.source && g(e, o) && s++
        }
        const o = s % 2 ? -1 : 1
        ;
        if (n && Math.sign(r.volume) !== o) {
          for (const e of r.faces) {
            const n = 3 * e + 1, r = t[n];
            t[n] = t[n + 1], t[n + 1] = r;
            if (flips) flips[e] = 1
          }
          r.volume = -r.volume
        }
        M += r.volume
      }
      return {
        boundaryEdges: h, nonManifoldEdges: f, windingErrors: d, degenerate: p, volume: M,
        components: m.size
      }
}
function v(e,t={}){const n=performance.now(),r=Math.max(1,Math.min(180,Math.round(+t.angle||+e?.approximation?.angle||10)))
      ;
      if (!e?.vertices || !e?.segments)
        throw new Error("Surface Builder: invalid spline cage");
      const s = t.cells || x(e);
      if (!s.fills?.length)
        throw new Error("Surface Builder: cage cells unresolved (" + s.status + ")");
      const o = [], a = [], c = new Map, u = []
      ;
      for (let n = 0; n < s.fills.length; n++) {
        const i = s.fills[n],
          l = t.builtCells?.[n] || y(e, i, r, t.sampleSegment), h =
          new Uint32Array(l.positions.length / 3),
          f = new Map(l.boundary.map(([e, t]) => [t, e]));
        for (let e = 0; e < h.length; e++) {
          const t = f.get(e)
          ;
          let n = void 0 === t ? void 0 : c.get(t);
          void 0 === n && (n = o.length / 3,
            o.push(l.positions[3 * e], l.positions[3 * e + 1], l.positions[3 * e + 2]),
            void 0 !== t && c.set(t, n)),
          h[e] = n
        }
        for (let e = 0; e < l.indices.length; e += 3)
          a.push(h[l.indices[e]], h[l.indices[e + (l.reverse ? 2 : 1)]],
          h[l.indices[e + (l.reverse ? 1 : 2)]]
        );
        u.push(l.report)
      }
      if (!a.length) throw new Error("Surface Builder: no triangles generated");
      const h = orientSurface(o, a, "closed-candidate" === s.status);
      return {
        positions: new Float32Array(o),
        indices: new Uint32Array(a),
        cells: s.fills,
        uv: [],
        report: {
          builder: "surface-builder-345-r5",
          meshValidation: h,
          adapter: "spline-cage",
          status: s.status,
      closed: "closed-candidate" === s.status, patchCells: s.fills.length, boundarySamples: c.size,
      interiorVertices: o.length / 3 - c.size, triangles: a.length / 3,
      loops: s.fills.reduce((e, t) => e + t.loops.length, 0), fillReports: u,
      topologyDiagnostics: s.diagnostics,
buildMilliseconds:performance.now()-n}}}
// Floating-point rank test, not an authored crease angle.
function patchCross(a,b){return [a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]];}
function patchUnit(a){const length=Math.hypot(...a);return length>0&&Number.isFinite(length)?a.map(v=>v/length):[0,0,0];}
function patchTransverse(du,dv,seam){
  // For a regular boundary this is the direction in the surface tangent
  // plane orthogonal to the common cubic derivative (sign is immaterial).
  const normal=patchCross(patchUnit(du),patchUnit(dv));
  return Math.hypot(...normal)>256*Number.EPSILON?patchUnit(patchCross(patchUnit(normal),patchUnit(seam))):[0,0,0];
}
function patchPlane(points){
  const origin=points[0],offset=p=>p.map((v,i)=>v-origin[i]);
  let axis=[0,0,0],normal=[0,0,0];
  for(const p of points){const v=offset(p);if(Math.hypot(...v)>Math.hypot(...axis))axis=v;}
  axis=patchUnit(axis);
  for(const p of points){const n=patchCross(axis,offset(p));if(Math.hypot(...n)>Math.hypot(...normal))normal=n;}
  return patchUnit(normal);
}
// Each record is keyed by the original authored edge, in canonical sample
// order, even when the parameterizer merged adjacent straight spans.
const patchProbeCount=9,patchProbeWords=patchProbeCount*3;
function patchCellTangents(data,build,boundary,wanted){
  const result={};
  if(!wanted?.size)return result;
  const prepared=build.prepared;
  const plane=prepared?null:patchPlane(build.loops.flatMap(loop=>loop.samples.map(sample=>sample.p)));
  const sideSamples=prepared?.sides.map(side=>new Map(side.map(sample=>[sample.key,sample])));
  for(const loop of build.loops)for(const side of loop.sideRanges){
    const {edge,reversed}=side.refs[0];if(!wanted.has(edge))continue;
    const cp=p(data,edge),values=new Float64Array((side.samples.length-1)*patchProbeWords);
    for(let i=1;i<side.samples.length;i++){
      const a=side.samples[i-1],b=side.samples[i],interval=Math.min(a.index,b.index);
      const k=side.patchSide,param=sideSamples?.[k];
      const A=param?.get(boundary.get(side.keys[i-1])),B=param?.get(boundary.get(side.keys[i]));
      for(let probe=0;probe<patchProbeCount;probe++){
        const fraction=(probe+1)/(patchProbeCount+1),t=(1-fraction)*Math.min(a.t,b.t)+fraction*Math.max(a.t,b.t);
        const off=interval*patchProbeWords+probe*3;
        if(!prepared){
          const seam=n.SurfacePatch.tangentVector(cp,reversed?1-t:t);
          const transverse=patchUnit(patchCross(plane,patchUnit(seam)));
          values[off]=transverse[0];values[off+1]=transverse[1];values[off+2]=transverse[2];
        }else{
          const along=reversed?1-fraction:fraction;
          const nativeT=A.bezierT+(B.bezierT-A.bezierT)*along;
          prepared.surface.kernel.boundaryTransverseInto(k,nativeT,values,off);
        }
      }
    }
    result[edge]=values;
  }return result;
}
    function triangulatePlanar(e, n, r, a, i) {
            const h = e[0].samples.map(e => e.p), f = h[0];
            let d = [0, 0, 0]
          ;
          for (let e = 0; e < h.length; e++)
            d = s(d, l(o(h[e], f), o(h[(e + 1) % h.length], f)));
          if (!(c(d) > 0))
            throw Error("SurfaceBuilder: planar contour has zero area");
          d = u(d);
          let p = 0;
          for (let e = 1; e < 3; e++) Math.abs(d[e]) > Math.abs(d[p]) && (p = e)
          ;
          const m = (p + 1) % 3, g = (p + 2) % 3, M = d[p] < 0 ? -1 : 1,
            b = e.flatMap(e => e.samples.map(e => e.p)),
            v = b.reduce((max, p) => Math.max(max, c(o(p, f))), 1e-30),
            y = e.map(e => e.samples.map(e => new t.Vector2((e.p[m] - f[m]) / v, M * (e.p[g] - f[g]) / v))),
            x = y.flat(), w = e.flatMap(e => e.keys),
            S = (e, t, n) => (x[t].x - x[e].x) * (x[n].y - x[e].y) - (x[t].y - x[e].y) * (x[n].x - x[e].x),
            A = (e, t) => e < t ? e + ":" + t : t + ":" + e
;let k=0;const z=[],q=y.map(e=>{const t=e.map((e,t)=>t);let n=!0;for(;n&&t.length>3;){n=!1;for(let r=0;r<t.length;r++){
          const s = e[t[(r + t.length - 1) % t.length]], o = e[t[r]], a = e[t[(r + 1) % t.length]],
            i = a.x - s.x, l = a.y - s.y, c = i * i + l * l, u =
            c ? ((o.x - s.x) * i + (o.y - s.y) * l) / c : -1;
          if (u > 0 && u < 1 && Math.abs(i * (o.y - s.y) - l * (o.x - s.x)) <= 1e-13 * Math.sqrt(c)) {
            t.splice(r, 1), n = !0;
            break
          }
        }
      }
          return z.push(...t.map(e => k + e)), k += e.length, t.map(t => e[t])
        }),
        // Ear clipping can emit zero-area ears across collinear corners (e.g. a T glyph cap).
        // Drop them; the unmatched chord they leave is re-split through its collinear samples below.
        E = t.ShapeUtils.triangulateShape(q[0], q.slice(1)).map(e => e.map(e => z[e])).filter(e => {
          const a = x[e[0]], b = x[e[1]], c = x[e[2]],
            l = Math.max((b.x - a.x) ** 2 + (b.y - a.y) ** 2, (c.x - b.x) ** 2 + (c.y - b.y) ** 2,
              (a.x - c.x) ** 2 + (a.y - c.y) ** 2);
          return Math.abs(S(...e)) > 1e-12 * l;
        }),
        I = new Set(E.flat()), j = [], F = new Set;
      let N = 0;
      for (const e of y) {
          for (let t = 0; t < e.length; t++) F.add(A(N + t, N + (t + 1) % e.length));
          N += e.length
        }
        const O = new Map;
        for (const e of E)
          for (let t = 0; t < 3; t++) {
          const n = e[t], r = e[(t + 1) % 3], s = A(n, r), o = O.get(s);
          o ? o.count++ : O.set(s, { a: n, b: r, count: 1 })
        }
        for (const [e, t] of O) {
          if (1 !== t.count || F.has(e)) continue;
          const { a: n, b: r }= t, s = x[n], o = x[r], a = o.x - s.x, i = o.y - s.y, l = a * a + i * i, c =
            Math.sqrt(l), u = [];
          for (let e = 0; e < x.length; e++) {
            if (e === n || e === r) continue;
            const t = x[e], o = ((t.x - s.x) * a + (t.y - s.y) * i) / l
          ;
          o > 1e-13 && o < 1 - 1e-13 && Math.abs(S(n, r, e)) <= 1e-13 * c && u.push([o, e])
        }
        u.length && (u.sort((e, t) => e[0] - t[0]), j.push([n, ...u.map(e => e[1]), r]))
      }
      for (const e of j) {
        const t = e[0], n = e.at(-1), r = E.findIndex(e => e.includes(t) && e.includes(n))
          ;
          if (r < 0) throw Error("SurfaceBuilder: missing planar boundary chord");
          const s = E[r], o = s.find(e => e !== t && e !== n), a = S(...s), i = [];
          for (let t = 0; t + 1 < e.length; t++) {
            const n = [e[t], e[t + 1], o];
            S(...n) * a < 0 && ([n[0], n[1]] = [n[1], n[0]]), i.push(n)
          }
          E[r] = i[0]
          ;
          for (let e = 1; e < i.length; e++) E.push(i[e])
        }
        const P = new Set, T = new Map;
        N = 0;
        let C = 0, V = 0;
        for (let e = 0; e < y.length; e++) {
          const t = y[e];
          let n = 0;
          for (let e = 0; e < t.length; e++) {
            const r = t[e], s = t[(e + 1) % t.length];
            n += r.x * s.y - r.y * s.x,
          P.add(A(N + e, N + (e + 1) % t.length))
        }
        C += (e ? -1 : 1) * Math.abs(n) / 2, N += t.length
      }
      for (const e of E) {
        let t = S(...e);
        if (!Number.isFinite(t) || 0 === t)
          throw Error("SurfaceBuilder: degenerate planar triangle");
        V += Math.abs(t) / 2;
        for (let t = 0; t < 3; t++) {
const n=A(e[t],e[(t+1)%3]);T.set(n,(T.get(n)||0)+1)}}
          if (!(C > 0) || Math.abs(V - C) > Math.max(1e-12, 1e-9 * C) ||
              [...P].some(e => 1 !== T.get(e)) || [...T].some(([e, t]) => t !== (P.has(e) ? 1 : 2)))
            throw Error("SurfaceBuilder: invalid or intersecting planar contours");
          for (const e of E) {
            let [t, n, r] = e
          ;
          S(t, n, r) < 0 && ([n, r] = [r, n]), a.push(w[t], w[n], w[r])
        }
        if(i)for (let e = 0; e < w.length; e++)
          i[2 * w[e]] = x[e].x * v, i[2 * w[e] + 1] = x[e].y * v;
        return {
          builder: "frame-planar",
          algorithm: "planar-even-odd",
          sides: n.sides,
          loops: e.length,
          holes: e.length - 1,
          boundary: w.length,
          interior: 0, triangles: E.length, preservedCollinearSamples: x.length - I.size,
          boundaryChordSplits: j.reduce((e, t) => e + t.length - 2, 0) }
      }
function y(e,r,h,f,d=!1,creaseEdges=null){const m=[],g=[],v=new Map,y={preview:d},x=function(e,r,h,f,d,m,g,v,y,x=null){
        if (!r.loops?.length || r.loops.some(l => l.length < 2))
          throw Error("SurfaceBuilder: a cell requires closed boundary loops");
        const w = r.loops.map(t => function(e, t, n, r, s, a, i) {
            const l = [], u = [], h = [];
            for (const o of t) {
          const t = e.segments[String(o.edge)];
          if (!t) throw new Error("Surface Builder: missing segment " + o.edge);
          const c = M(e, o, n, r, i), f = o.reversed ? t.b : t.a, d = o.reversed ? t.a : t.b, p = [], m = [];
          for (let e = 0; e < c.length; e++) {
          const t = c[e], n = 0 === e, r = e === c.length - 1, i =
            n ? "v:" + f : r ? "v:" + d : "s:" + o.edge + ":" + t.index;
          let h = s.get(i);
          void 0 === h && (h = a.length / 3, s.set(i, h), a.push(t.p[0], t.p[1], t.p[2])),
          p.push(t),
          m.push(h),
          l.length && 0 === e || (l.push(t), u.push(h))
        }
        h.push({
          samples: p, keys: m, refs: [o] })
    }
    if (l.length > 1 && c(o(l[0].p, l.at(-1).p)) < 1e-8 && (l.pop(), u.pop()), l.length < 3)
      throw new Error("Surface Builder: cell boundary is degenerate");
    return { samples: l, keys: u, sideRanges: h, fractions: b(l) }
      }(e, t, h, f, d, m, y)), S = m.length / 3;
    x && (x.loops = w);
    if (r.planar && w.length === 1 && w[0].keys.length === 4 && classifySurfaceCell(e, r)?.flat) {
      const ids = w[0].keys;
      g.push(ids[0], ids[1], ids[2], ids[0], ids[2], ids[3]);
      return {
        builder: "frame-planar",
        algorithm: "planar-two-triangles",
        sides: 4,
        loops: 1,
        holes: 0,
        boundary: 4,
        interior: 0,
        triangles: 2,
        preservedCollinearSamples: 0,
        boundaryChordSplits: 0
      };
    }
    const A = r.planar && 1 === w.length && r.loops[0].length <= 5 &&
      function(e) {
      const t = e.samples.map(e => e.p);
      if (t.length < 4) return !1;
      const n = t[0];
      let r = [0, 0, 0];
      for (let e = 1; e + 1 < t.length; e++) {
const s=l(o(t[e],n),o(t[e+1],n));c(s)>c(r)&&(r=s)}let s=0;for(let e=1;e<3;e++)Math.abs(r[e])>Math.abs(r[s])&&(s=e)
          ;
          const a = (s + 1) % 3, i = (s + 2) % 3,
            u = Math.max(...t.map(e => c(o(e, n))), 1e-30), h = 1e-10,
            f = t.map(e => [(e[a] - n[a]) / u, (e[i] - n[i]) / u]),
            d = (e, t, n) => (t[0] - e[0]) * (n[1] - e[1]) - (t[1] - e[1]) * (n[0] - e[0]);
          for (let e = 0; e < f.length; e++)
            for (let t = e + 2; t < f.length; t++) {
if(0===e&&t===f.length-1)continue;const n=f[e],r=f[(e+1)%f.length],s=f[t],o=f[(t+1)%f.length]
          ;
          if (Math.max(n[0], r[0]) + h < Math.min(s[0], o[0]) || Math.max(s[0], o[0]) +
              h < Math.min(n[0], r[0]) || Math.max(n[1], r[1]) + h < Math.min(s[1], o[1]) ||
              Math.max(s[1], o[1]) + h < Math.min(n[1], r[1]))
            continue;
          const a = d(n, r, s), i = d(n, r, o), l = d(s, o, n), c = d(s, o, r)
          ;
          if ((a > h && i < -h || a < -h && i > h) && (l > h && c < -h || l < -h && c > h))
            return !0
        }
        return !1
      }(w[0]);
      if (x && (x.folded = A), (r.planar || w.length > 1) && !A) {
        const e = [m.length, g.length, v.length];
        try {
          return triangulatePlanar(w, r, 0, g, v)

    } catch (t) {
      if (1 !== w.length || r.loops[0].length < 2 || r.loops[0].length > 5)
        throw t;
      m.length = e[0], g.length = e[1],
          v.length = e[2], x && (x.folded = !0)
        }
      }
      const k = w[0],
        z = function(e, t) {
        const n = t.sideRanges.map(t => {
            const n = t.refs[0], r = p(e, String(n.edge));
            return { ...t, cp: n.reversed ? r.reverse() : r, parts: [t] }
          }),
          r = (e, t) => {
          const n = e.cp[0], r = t.cp[3], s = o(r, n), a = c(s)
          ;
          return !!a && i(o(e.cp[3], n), o(r, t.cp[0])) > 0 && [...e.cp, ...t.cp].every(
            e => c(l(o(e, n), s)) <= 1e-9 * a * a
          )
        };
        let h = !0;
        for (; h && n.length > 2;) {
          h = !1;
          for (let e = 0; e < n.length; e++) {
            const t = (e + 1) % n.length, i = n[e], l = n[t];
            if (!r(i, l)) continue
          ;
          const c = i.cp[0], u = l.cp[3], f = o(u, c),
            d = {
            cp: [c, s(c, a(f, 1 / 3)), s(c, a(f, 2 / 3)), u],
            parts: [...i.parts, ...l.parts],
            refs: [...i.refs, ...l.refs],
            samples: [...i.samples.slice(0, -1), ...l.samples],
            keys: [...i.keys.slice(0, -1), ...l.keys]
          };
          0 === t ? (n.pop(),
          n[0] = d) : n.splice(e, 2, d), h = !0;
        break
      }
    }
    return n.forEach((e, t) => {
        for (const n of e.parts)
          n.patchSide = t, e.parts.length > 1 && (n.patchChord = [e.cp[0], e.cp[3]]);
        if (e.parts.length > 1) {
          const t = e.cp[0], n = o(e.cp[3], t), r = i(n, n);
          e.samples = e.samples.map(e => {
          const s = Math.max(0, Math.min(1, i(o(e.p, t), n) / r));
          return { ...e, t: s, bezierT: s, tangent: u(n) }
        })
    }
  }),
n
}(e, k), q = z.length;
if (q < 2 || q > 5)
throw Error("SurfaceBuilder: a nonplanar cell requires 2, 3, 4 or 5 curve sides")
        ;
        const E = z.map(e => e.cp),
          I = z.map(e => e.samples.map(e => ({ ...e, p: e.p, t: e.t, bezierT: e.t }))),
          j = Math.max(1,
          Math.min(...r.loops[0].map(t => +e.segments[String(t.edge)]?.approximation?.angle || h))
        );
        {
          const e = z.flatMap(e => e.keys.slice(0, -1)),
            t = new Map([...d].map(([e, t]) => [t, e])),
            r = I.map((e, n) => e.map((e, r) => ({ ...e, key: t.get(z[n].keys[r]) }))),
            s = n.buildCell({
              edges: E, samples: r, angleMax: x?.preview ? Math.max(4, j) : j, probes: 64, axis: "auto",
          maxVertices: 25e4, preview: !!x?.preview });
      if (x && (x.prepared = s.prepared), s.boundaryCount !== e.length)
        throw Error("SurfaceBuilder: boundary mapping mismatch")
          ;
          for (let t = 0; t < s.boundaryCount; t++)
            for (let n = 0; n < 3; n++)
            if (s.positions[3 * t + n] !== m[3 * e[t] + n])
            throw Error("SurfaceBuilder: canonical boundary changed");
          for (let t = s.boundaryCount; t < s.positions.length / 3; t++)
            e.push(m.length / 3),
          m.push(s.positions[3 * t], s.positions[3 * t + 1], s.positions[3 * t + 2]);
          for (let t = 0; t < s.indices.length; t++)
            g.push(e[s.indices[t]]);
          for (let t = 0; t < e.length; t++)
            v[2 * e[t]] = s.uv[2 * t], v[2 * e[t] + 1] = s.uv[2 * t + 1];
          return {
            builder: "surface-builder-r12",
          version: n.version, algorithm: s.meta.algorithm, sides: q, loops: 1, boundary: s.boundaryCount,
          interior: m.length / 3 - S, triangles: s.indices.length / 3, angleMax: s.meta.angleMax,
          probeBudget: 64, probes: s.field.probes?.length || 0,
          parameterization: s.prepared.parameterization,
          boundaryPrecisionLimited: I.some(e => e.some(e => e.precisionLimited)),
          limited: !!s.meta.limited, underresolved: !!s.meta.underresolved, qualityGuaranteed: !1,
          qualityStage: x?.preview ? "preview" : "built",
          timing: s.timing, plan: s.meta }
      }
    }(e, r, h, new Map, v, m, g, [], f, y);
    return {
      positions: new Float64Array(m),
      indices: new Uint32Array(g),
      boundary: [...v],
      crossTangents: patchCellTangents(e, y,
        creaseEdges?.size ? new Map([...v].map(([key, id]) => [id, key])) : null,
        creaseEdges
      ),
      report: x,
      enclosure: y.prepared?.surface?.kernel?.enclosure?.() || null
    }
  }
function x(data,previous){return requireSplineWasm().resolveCage(data,previous);}
    return v.triangulatePlanar = triangulatePlanar,
    v.cell = y,
    v.resolve = x,
    v.orient = orientSurface,
    v.patchCross = patchCross,
    v.patchTransverse = patchTransverse,
    v.patchProbeCount = patchProbeCount,
    v
  }
  const d = f(p(), n)
;function p(){function e(e,t,n,r,s){let o,a;if(s===function(e,t,n,r){let s=0;for(let o=t,a=n-r;o<n;o+=r)s+=(e[a]-e[o])*(e[o+1]+e[a+1]),a=o;return s
    }(e, t, n, r) > 0)
    for (o = t; o < n; o += r) a = x(o, e[o], e[o + 1], a);
  else for (o = n - r; o >= t; o -= r) a = x(o, e[o], e[o + 1], a);
  return a && m(a, a.next) && (w(a), a = a.next), a
}
function t(e, t) {
  if (!e) return e;
  t || (t = e);
  let n, r = e;
  do {
    if (n = !1,
        r.steiner || !m(r, r.next) && 0 !== p(r.prev, r, r.next))
        r = r.next;
      else {
        if (w(r), r = t = r.prev, r === r.next) break;
        n = !0 }
    } while (n || r !== t);
    return t
  }
  function n(e, i, l, c, h, f, d) {
    if (!e) return;
    !d && f && function(e, t, n, r) {
      let s = e;
      do {
        0 === s.z && (s.z = u(s.x, s.y, t, n, r)),
          s.prevZ = s.prev, s.nextZ = s.next, s = s.next
        } while (s !== e);
        s.prevZ.nextZ = null,
        s.prevZ = null,
        function(e) {
          let t, n, r, s, o, a, i, l, c = 1;
          do {
            for (n = e, e = null, o = null, a = 0; n;) {
              for (a++, r = n, i = 0, t = 0; t < c && (i++, r = r.nextZ, r); t++);
          for (l = c; i > 0 || l > 0 && r;)
            0 !== i && (0 === l || !r || n.z <= r.z) ? (s = n, n = n.nextZ, i--) : (s = r, r = r.nextZ, l--),
          o ? o.nextZ = s : e = s,
          s.prevZ = o,
          o = s;
          n = r
        }
        o.nextZ = null, c *= 2
      } while (a > 1)
    }(s)
  }(e, c, h, f);
  let p, m, g = e;
  for (; e.prev !== e.next;)
    if (p = e.prev, m = e.next,
      f ? s(e, c, h, f) : r(e))
      i.push(p.i / l | 0), i.push(e.i / l | 0), i.push(m.i / l | 0), w(e), e = m.next, g = m.next;
    else if ((e = m) === g) {
      d ? 1 === d ? n(e = o(t(e), i, l), i, l, c, h, f, 2) : 2 === d &&
        a(e, i, l, c, h, f) : n(t(e), i, l, c, h, f, 1);
      break
    }
  }
  function r(e) {
    const t = e.prev, n = e, r = e.next
      ;
      if (p(t, n, r) >= 0) return !1;
      const s = t.x, o = n.x, a = r.x, i = t.y, l = n.y, c = r.y, u = s < o ? s < a ? s : a : o < a ? o : a,
        h = i < l ? i < c ? i : c : l < c ? l : c, d = s > o ? s > a ? s : a : o > a ? o : a,
        m = i > l ? i > c ? i : c : l > c ? l : c;
      let g = r.next;
      for (; g !== t;) {
        if (g.x >= u && g.x <= d && g.y >= h && g.y <= m && f(s, i, o, l, a, c, g.x, g.y) &&
            p(g.prev, g, g.next) >= 0)
          return !1;
        g = g.next
      }
      return !0
    }
    function s(e, t, n, r) {
      const s = e.prev, o = e, a = e.next;
      if (p(s, o, a) >= 0) return !1
      ;
      const i = s.x, l = o.x, c = a.x, h = s.y, d = o.y, m = a.y, g = i < l ? i < c ? i : c : l < c ? l : c,
        M = h < d ? h < m ? h : m : d < m ? d : m, b = i > l ? i > c ? i : c : l > c ? l : c,
        v = h > d ? h > m ? h : m : d > m ? d : m, y = u(g, M, t, n, r), x = u(b, v, t, n, r);
      let w = e.prevZ, S = e.nextZ;
      for (; w && w.z >= y && S && S.z <= x;) {
        if (w.x >= g && w.x <= b && w.y >= M && w.y <= v && w !== s &&
            w !== a && f(i, h, l, d, c, m, w.x, w.y) && p(w.prev, w, w.next) >= 0)
          return !1;
        if (w = w.prevZ,
          S.x >= g && S.x <= b && S.y >= M && S.y <= v && S !== s && S !== a &&
            f(i, h, l, d, c, m, S.x, S.y) && p(S.prev, S, S.next) >= 0)
          return !1;
        S = S.nextZ
      }
for(;w&&w.z>=y;){if(w.x>=g&&w.x<=b&&w.y>=M&&w.y<=v&&w!==s&&w!==a&&f(i,h,l,d,c,m,w.x,w.y)&&p(w.prev,w,w.next)>=0)return!1;w=w.prevZ}for(;S&&S.z<=x;){
        if (S.x >= g && S.x <= b && S.y >= M && S.y <= v && S !== s &&
            S !== a && f(i, h, l, d, c, m, S.x, S.y) && p(S.prev, S, S.next) >= 0)
          return !1;
        S = S.nextZ
      }
      return !0
    }
    function o(e, n, r) {
      let s = e;
      do {
        const t = s.prev, o = s.next.next;
        !m(t, o) && g(t, s, s.next, o) && v(t, o) && v(o, t) && (n.push(t.i / r | 0),
        n.push(s.i / r | 0), n.push(o.i / r | 0), w(s), w(s.next), s = e = o),
      s = s.next
    } while (s !== e);
    return t(s)
  }
  function a(e, r, s, o, a, i) {
    let l = e;
    do {
      let e = l.next.next;
      for (; e !== l.prev;) {
        if (l.i !== e.i && d(l, e)) {
          let c = y(l, e);
          return l = t(l, l.next), c = t(c, c.next),
          n(l, r, s, o, a, i, 0), void n(c, r, s, o, a, i, 0)
        }
        e = e.next
      }
      l = l.next
    } while (l !== e)
  }
  function i(e, t) {
    return e.x - t.x }
  function l(e, n) {
    const r = function(e, t) {
      let n, r = t, s = -1 / 0;
      const o = e.x, a = e.y;
      do {
        if (a <= r.y && a >= r.next.y && r.next.y !== r.y) {
          const e = r.x + (a - r.y) * (r.next.x - r.x) / (r.next.y - r.y);
          if (e <= o && e > s && (s = e, n = r.x < r.next.x ? r : r.next, e === o))
            return n
        }
        r = r.next
      } while (r !== t);
      if (!n) return null;
      const i = n, l = n.x, u = n.y;
      let h, d = 1 / 0;
      r = n;
      do {
          o >= r.x && r.x >= l && o !== r.x && f(a < u ? o : s, a, l, u, a < u ? s : o, a, r.x, r.y) &&
            (h = Math.abs(a - r.y) / (o - r.x),
            v(r, e) && (h < d || h === d && (r.x > n.x || r.x === n.x && c(n, r))) && (n = r, d = h)),
          r = r.next
        } while (r !== i);
        return n
      }(e, n);
      if (!r) return n;
      const s = y(r, e);
      return t(s, s.next),
t(r,r.next)}function c(e,t){return p(e.prev,e,t.prev)<0&&p(t.next,e,e.next)<0}function u(e,t,n,r,s){
      return (e = 1431655765 & ((e = 858993459 & ((e = 252645135 & ((e =
                      16711935 & ((e = (e - n) * s | 0) | e << 8)) | e << 4)) | e << 2)) | e << 1)) |
        (t = 1431655765 & ((t = 858993459 & ((t = 252645135 & ((t = 16711935 & ((t = (t - r) * s | 0) |
                        t << 8)) | t << 4)) | t << 2)) | t << 1)) << 1
    }
    function h(e) {
      let t = e, n = e;
      do {
        (t.x < n.x || t.x === n.x && t.y < n.y) && (n = t), t = t.next
      } while (t !== e);
      return n
    }
    function f(e, t, n, r, s, o, a, i) {
      return (s - a) * (t - i) >= (e - a) * (o - i) && (e - a) * (r - i) >= (n - a) * (t - i) &&
        (n - a) * (o - i) >= (s - a) * (r - i)
    }
    function d(e, t) {
      return e.next.i !== t.i && e.prev.i !== t.i && !function(e, t) {
        let n = e;
        do {
          if (n.i !== e.i && n.next.i !== e.i && n.i !== t.i && n.next.i !== t.i &&
              g(n, n.next, e, t))
            return !0;
          n = n.next
        } while (n !== e);
        return !1
      }(e, t) && (v(e, t) && v(t, e) && function(e, t) {
          let n = e, r = !1
        ;
        const s = (e.x + t.x) / 2, o = (e.y + t.y) / 2;
        do {
          n.y > o != n.next.y > o && n.next.y !== n.y && s < (n.next.x - n.x) * (o - n.y) / (n.next.y - n.y) +
            n.x && (r = !r),
          n = n.next
        } while (n !== e);
        return r
    }(e, t) && (p(e.prev, e, t.prev) || p(e, t.prev, t)) || m(e, t) &&
      p(e.prev, e, e.next) > 0 && p(t.prev, t, t.next) > 0)
}
function p(e, t, n) {
  const r = (t.y - e.y) * (n.x - t.x), s = (t.x - e.x) * (n.y - t.y), o = r - s;
  return Math.abs(o) <= 32 * Number.EPSILON * (Math.abs(r) + Math.abs(s)) ? 0 : o
}
    function m(e, t) {
      return e.x === t.x && e.y === t.y }
    function g(e, t, n, r) {
      const s = b(p(e, t, n)), o = b(p(e, t, r)), a = b(p(n, r, e)), i = b(p(n, r, t));
      return s !== o && a !== i || !(0 !== s || !M(e, n, t)) || !(0 !== o || !M(e, r, t)) ||
        !(0 !== a || !M(n, e, r)) || !(0 !== i || !M(n, t, r))
    }
    function M(e, t, n) {
      return t.x <= Math.max(e.x, n.x) && t.x >= Math.min(e.x, n.x) &&
        t.y <= Math.max(e.y, n.y) && t.y >= Math.min(e.y, n.y)
    }
    function b(e) {
      return e > 0 ? 1 : e < 0 ? -1 : 0 }
    function v(e, t) {
      return p(e.prev, e, e.next) < 0 ? p(e, t, e.next) >= 0 && p(e, e.prev, t) >= 0 :
        p(e, t, e.prev) < 0 || p(e, e.next, t) < 0
    }
    function y(e, t) {
      const n = new S(e.i, e.x, e.y), r = new S(t.i, t.x, t.y), s = e.next, o = t.prev;
      return e.next = t, t.prev = e, n.next = s, s.prev = n, r.next = n, n.prev = r,
      o.next = r, r.prev = o, r
    }
    function x(e, t, n, r) {
      const s = new S(e, t, n);
      return r ? (s.next = r.next, s.prev = r, r.next.prev = s, r.next = s) : (s.prev = s, s.next = s), s
    }
    function w(e) {
      e.next.prev = e.prev,
      e.prev.next = e.next,
      e.prevZ && (e.prevZ.nextZ = e.nextZ),
      e.nextZ && (e.nextZ.prevZ = e.prevZ)
    }
    function S(e, t, n) {
      this.i = e,
      this.x = t,
      this.y = n,
      this.prev = null,
      this.next = null,
      this.z = 0,
      this.prevZ = null,
      this.nextZ = null,
      this.steiner = !1
    }
    class A {
      static area(e) {
        const t = e.length;
        let n = 0
        ;
        for (let r = t - 1, s = 0; s < t; r = s++)
          n += e[r].x * e[s].y - e[s].x * e[r].y;
        return .5 * n
      }
      static isClockWise(e) {
        return A.area(e) < 0 }
      static triangulateShape(t, r) {
        const s = [], o = [], a = [];
        k(t), z(s, t);
        let c = t.length;
        r.forEach(k);
        for (let e = 0; e < r.length; e++) o.push(c),
        c += r[e].length, z(s, r[e]);
        const u = function(t, r, s = 2) {
          const o = r && r.length, a = o ? r[0] * s : t.length;
          let c = e(t, 0, a, s, !0);
          const u = [];
          if (!c || c.next === c.prev) return u;
          let f, d, p, m, g, M, b;
          if (o && (c = function(t, n, r, s) {
                const o = [];
                let a, c, u, f, d;
                for (a = 0,
          c = n.length;
          a < c;
          a++)
          u = n[a] * s,
        f = a < c - 1 ? n[a + 1] * s : t.length,
        d = e(t, u, f, s, !1),
        d === d.next && (d.steiner = !0),
        o.push(h(d));
        for (o.sort(i), a = 0; a < o.length; a++) r = l(o[a], r);
        return r
      }(t, r, c, s)),
    t.length > 80 * s) {
    f = p = t[0], d = m = t[1];
    for (let e = s; e < a; e += s)
      g = t[e],
          M = t[e + 1], g < f && (f = g), M < d && (d = M), g > p && (p = g), M > m && (m = M);
          b = Math.max(p - f, m - d), b = 0 !== b ? 32767 / b : 0
        }
        return n(c, u, s, f, d, b, 0), u
      }(s, o);
      for (let e = 0; e < u.length; e += 3) a.push(u.slice(e, e + 3));
      return a
    }
  }
  function k(e) {
    const t = e.length
      ;
      t > 2 && e[t - 1].equals(e[0]) && e.pop()
    }
    function z(e, t) {
      for (let n = 0; n < t.length; n++) e.push(t[n].x), e.push(t[n].y)
    }
    return {
      Vector2: class {
        constructor(e, t) {
          this.x = e, this.y = t }
        equals(e) {
          return this.x === e.x && this.y === e.y }
      }, ShapeUtils: A
    }
  }
  const m = (e = [0, 0, 0]) => [+e[0] || 0, +e[1] || 0, +e[2] || 0],
    g = (e, t) => [e[0] + t[0], e[1] + t[1], e[2] + t[2]],
    M = (e, t) => [e[0] - t[0], e[1] - t[1], e[2] - t[2]], b = (e, t) => [e[0] * t, e[1] * t, e[2] * t],
    v = (e, t) => e[0] * t[0] + e[1] * t[1] + e[2] * t[2],
    y = (e, t) => [e[1] * t[2] - e[2] * t[1], e[2] * t[0] - e[0] * t[2], e[0] * t[1] - e[1] * t[0]],
    x = e => Math.hypot(e[0], e[1], e[2]), w = e => {
    let t = x(e);
    return t > 1e-9 ? b(e, 1 / t) : [0, 0, 0]
  },
    S = (e, t, n) => [e[0] + (t[0] - e[0]) * n, e[1] + (t[1] - e[1]) * n, e[2] + (t[2] - e[2]) * n],
    A = (e, t) => x(M(e, t)), k = (e, t, n = 1e-7) => A(e, t) <= n,
    z = e => Array.isArray(e) && e.length >= 3 && e.slice(0, 3).every(Number.isFinite)
  ;
  function q(e) {
    if (!e || "object" != typeof e) throw new Error("invalid spline data");
    return delete e.autoBorder,
    delete e.patchCells,
    e.version = Math.max(2, Math.round(+e.version || 0)),
    e.approximation = {
    angle: Math.max(1, Math.round(+e.approximation?.angle || 10)) },
  e.vertices = e.vertices || {},
  e.segments = e.segments || {},
  e.sequences = Array.isArray(e.sequences) ? e.sequences : [],
  e.freeHandles = e.freeHandles || {},
  e
}
function E(e = { angle: 10 }) {
  return q({
    version: 2, approximation: { angle: Math.max(1, Math.round(+e.angle || 10)) }, next: 1, vertices: {},
    segments: {}, sequences: [], freeHandles: {} })
}
function I(e) {
return q(structuredClone(e)) }
const j = (e, t) => t + (e.next++).toString(36)
  ;
  function F(e, t) {
    let n = j(e, "v");
    return e.vertices[n] = m(t), n }
  function N(e, t = !1) {
    let n = { id: j(e, "q"), segments: [], closed: !!t, first: null };
    return e.sequences.push(n), n.id
  }
  function O(e, t, n, r, s = [0, 0, 0], o = [0, 0, 0]) {
    if (!e.vertices[n] || !e.vertices[r] || n === r)
      throw new Error("invalid spline segment endpoints");
    let a = e.sequences.at(-1);
    if (a?.id !== t) a = e.sequences.find(e => e.id === t);
    if (!a) throw new Error("spline sequence not found");
    let i = j(e, "s");
    return e.segments[i] = { id: i, a: n, b: r, ha: m(s),
    hb: m(o), sequence: t },
  a.segments.push(i),
  a.first || (a.first = n),
  i
}
function P(e, t) {
  let n = "string" == typeof t ? e.segments[t] : t;
  if (!n) return null;
  let r = e.vertices[n.a], s = e.vertices[n.b];
  return r && s ? [r, g(r, n.ha), g(s, n.hb), s] : null
}
function T(e, t) {
    let [n, r, s, o] = e, a = 1 - t, i = a * a, l = t * t;
    return [
      a * i * n[0] + 3 * i * t * r[0] + 3 * a * l * s[0] + l * t * o[0],
      a * i * n[1] + 3 * i * t * r[1] + 3 * a * l * s[1] + l * t * o[1],
      a * i * n[2] + 3 * i * t * r[2] + 3 * a * l * s[2] + l * t * o[2]
    ]
  }
  function C(e, t) {
    let [n, r, s, o] = e, a = 1 - t
    ;
    return [
      3 * a * a * (r[0] - n[0]) + 6 * a * t * (s[0] - r[0]) + 3 * t * t * (o[0] - s[0]),
      3 * a * a * (r[1] - n[1]) + 6 * a * t * (s[1] - r[1]) + 3 * t * t * (o[1] - s[1]),
      3 * a * a * (r[2] - n[2]) + 6 * a * t * (s[2] - r[2]) + 3 * t * t * (o[2] - s[2])
    ]
  }
  function V(e, t, n = 0) {
    let r = C(e, t), s = x(r);
    if (s > 1e-11) return b(r, 1 / s)
    ;
    let o = n || (t >= 1 ? -1 : 1);
    for (let n = 1e-8; n <= .01; n *= 10)
      if (r = C(e, Math.max(0, Math.min(1, t + o * n))), s = x(r), s > 1e-11)
      return b(r, 1 / s);
    return [0, 0, 0]
  }
  let splineWasmBridge=null;
  function requireSplineWasm(){
    const b=splineWasmBridge||globalThis.frameWasm;
    if(!b||typeof b.splineAdaptiveBreaks!=='function')throw Error('Frame WASM spline sampler unavailable');
    return b;
  }
  function U(cp,angle){
    return requireSplineWasm().splineAdaptiveBreaks(cp,angle);
  }
  // Repeat lookups during topology, crease and display passes use the same edge.
  // Check all coordinates by value since live edits mutate arrays in place.
  let lastBreaks=new WeakMap(),breakWords=0;
  const endKnots=Object.freeze([Object.freeze({t:0}),Object.freeze({t:1})]);
  function splineBreaks(data,id,approximation=data.approximation,cp=null){
    const edge=data.segments[id];
    if(!cp&&rt(data.vertices[edge.a],data.vertices[edge.b],edge.ha,edge.hb))return endKnots;
    cp??=P(data,edge);
    const angle=Math.max(1,Math.round(+edge.approximation?.angle||+approximation?.angle||10));
    const prev=lastBreaks.get(edge);
    if(prev?.angle===angle){
      let same=true;
      for(let j=0;j<4&&same;j++)for(let k=0;k<3;k++)
        if(!Object.is(prev.controls[3*j+k],cp[j][k])){same=false;break;}
      if(same)return prev.knots;
    }
    const relative=cp.map(p=>M(p,cp[0]));
    const key=frameValueKey([angle,relative]);
    let knots=St.get(key);
    if(!knots){
      knots=U(relative,angle);
      if(St.size>=2048)St.delete(St.keys().next().value);
      St.set(key,knots);
    }
    if(knots.length<=512){
      if((breakWords+=knots.length+12)>65536){lastBreaks=new WeakMap();breakWords=0;}
      const controls=prev?.controls||new Float64Array(12);
      for(let i=0;i<4;i++)controls.set(cp[i],3*i);
      lastBreaks.set(edge,{angle,controls,knots});
    }
    return knots;
  }
  function Z(e, t, n = e.approximation) {
    let r = P(e, t), s = e.segments[t];
    if (r && s && rt(r[0], r[3], s.ha, s.hb))
      return [0, 1].map(parameter => ({
          t: parameter,
          stationary: false,
          precisionLimited: false,
          position: r[parameter ? 3 : 0].slice(),
          exactTangent: V(r, parameter),
          originalSpanID: t,
          hardOrSoft: s.soft ? "soft" : "hard"
        }));
    if (!r || !s) return [];
    const d=splineBreaks(e,t,n,r),soft=s.soft?'soft':'hard';
  return d.map(e => ({
        ...e, position: T(r, e.t), exactTangent: V(r, e.t), originalSpanID: t,
        hardOrSoft: e.t <= 1e-9 || e.t >= 1 - 1e-9 ? soft : "soft"
      }))
}
  function $(e) {
    let t = [];
    for (let n of e.sequences) {
      let r = [];
      for (let t = 0; t < n.segments.length; t++) {
        let s = n.segments[t], o = Z(e, s);
        for (let e = t ? 1 : 0; e < o.length; e++) {
          let t = o[e], a = { sequenceId: n.id, segmentId: s, ...t }
          ;
          r.length && k(r.at(-1).position, a.position, 1e-10) ? r[r.length - 1] = a : r.push(a)
        }
      }
      n.closed && r.length > 1 && k(r[0].position, r.at(-1).position) && r.pop(),
      t.push({ id: n.id, closed: n.closed, first: n.first, points: r })
    }
    return t
  }
  function Q(e, t, n) {
    let r = e.segments[t], s = r && e.sequences.find(e => e.id === r.sequence);
    if (!r || !s) throw new Error("spline segment not found");
    n = Math.max(1e-6, Math.min(.999999, n === 0 ? 0 : +n || .5))
    ;
    let o = P(e, r),
      a = !e.motionFrames && x(r.ha) < 1e-9 && x(r.hb) < 1e-9,
      [i, l] = function(e, t = .5) {
      let n = S(e[0], e[1], t), r = S(e[1], e[2], t), s = S(e[2], e[3], t), o = S(n, r, t), a =
        S(r, s, t), i = S(o, a, t);
      return [[e[0], n, o, i], [i, a, s, e[3]]]
    }(o, n), c = F(e, i[3]), u = {
      ...r, id: t,
    a: r.a, b: c, ha: a ? [0, 0, 0] : M(i[1], i[0]), hb: a ? [0, 0, 0] : M(i[2], i[3]),
    sequence: r.sequence }, h = j(e, "s"),
    f = {
    ...r, id: h, a: c, b: r.b, ha: a ? [0, 0, 0] : M(l[1], l[0]), hb: a ? [0, 0, 0] : M(l[2], l[3]),
    sequence: r.sequence
  };
  e.segments[t] = u, e.segments[h] = f
    ;
    let d = s.segments.indexOf(t);
    return s.segments.splice(d + 1, 0, h),
    e.sourceCells?.forEach(cell => {
        if (Array.isArray(cell)) {
          const out = [];
          for (let i = 0; i < cell.length; i++) {
            const u = cell[i], v = cell[(i + 1) % cell.length];
            out.push(u);
            if (u === r.a && v === r.b || u === r.b && v === r.a)
              out.push(c);
          }
          cell.splice(0, cell.length, ...out);
        } else if (cell?.loops) {
          cell.loops = cell.loops.map(loop => loop.flatMap(ref =>
                ref.edge === t ? (ref.reversed ? [{ edge: h, reversed: true }, ref] : [ref,
                  { edge: h, reversed: false }
                ]) : [ref]));
        }
      }),
    { vertex: c, left: t, right: h, t: n }
  }
  function K(e) {
    let t = new Set;
    for (let n of Object.keys(e.segments)) {
      let r = e.segments[n];
      r && e.vertices[r.a] && e.vertices[r.b] && r.a !== r.b ? (t.add(r.a),
      t.add(r.b)) : delete e.segments[n]
  }
  for (let t of e.sequences)
    if (t.segments = t.segments.filter(n => e.segments[n]?.sequence === t.id), t.segments.length) {
    let n = e.segments[t.segments[0]], r = e.segments[t.segments.at(-1)];
    t.first = n.a,
      t.closed = t.segments.length >= 2 && r.b === n.a
    } else t.first = null, t.closed = !1;
    e.sequences = e.sequences.filter(e => e.segments.length);
    for (let n of Object.keys(e.vertices))
      t.has(n) || delete e.vertices[n]
    ;
    if (e.freeHandles)
      for (let t of Object.keys(e.freeHandles))
      e.vertices[t] || delete e.freeHandles[t];
    return e
  }
  function Y(e, t) {
    let n = P(e, t.id);
    return t.reversed ? n.slice().reverse() : n
  }
const X=(()=>{
  const dot = (a, b) => {
    let value = 0;
    for (let k = 0; k < a.length; k++) value += a[k] * b[k];
    return value;
  },
    sub = (a, b) => {
    const value = new Array(a.length);
    for (let k = 0; k < a.length; k++) value[k] = a[k] - b[k];
    return value;
  };
  const gauss=[
    [.005299532504175,.013576229705877],[.027712488463384,.031126761969324],
    [.067184398806084,.047579255841246],[.122297795822499,.062314485627767],
    [.191061877798678,.074797994408288],[.270991611171386,.084578259697501],
    [.359198224610371,.091301707522462],[.452493745081181,.094725305227534],
    [.547506254918819,.094725305227534],[.640801775389629,.091301707522462],
    [.729008388828614,.084578259697501],[.808938122201322,.074797994408288],
    [.877702204177501,.062314485627767],[.932815601193916,.047579255841246],
    [.972287511536616,.031126761969324],[.994700467495825,.013576229705877]
  ];
  function value(cp,t){const s=1-t;return cp[0].map((_,k)=>s*s*s*cp[0][k]+3*s*s*t*cp[1][k]+3*s*t*t*cp[2][k]+t*t*t*cp[3][k]);}
  function derivative(cp,t){const s=1-t;return cp[0].map((_,k)=>3*(s*s*(cp[1][k]-cp[0][k])+2*s*t*(cp[2][k]-cp[1][k])+t*t*(cp[3][k]-cp[2][k])));}
  function jet(cp, t) {
    const s = 1 - t;
    return {
      p: value(cp, t), d: derivative(cp, t),
      dd: cp[0].map((_, k) => 6 * (s * (cp[2][k] - 2 * cp[1][k] + cp[0][k]) + t * (cp[3][k] - 2 * cp[2][k] +
              cp[1][k])))
    };
  }
  function fit(P0,P3,A,B,samples,{iterations=6,seed=null}={}){
    const scale=Math.max(Math.hypot(...sub(P3,P0)),...samples.map(q=>Math.hypot(...sub(q.p,P0))),1e-30);
    const end=sub(P3,P0).map(x=>x/scale),S=samples.map(q=>({p:sub(q.p,P0).map(x=>x/scale),u:q.t,w:q.w??1}));
    const make=(a,b)=>[end.map(()=>0),A.map(x=>x*a),end.map((x,k)=>x-B[k]*b),end];
    function solve(current=null){let aa=0,ab=0,bb=0,ar=0,br=0;
      for(const q of S){const t=q.u,s=1-t,u=3*s*s*t,v=-3*s*t*t,r=q.p.map((x,k)=>x-end[k]*t*t*(3-2*t));
        let U=A.map(x=>x*u),V=B.map(x=>x*v),R=r;
        if (current) {
          const D = derivative(current, t), L = dot(D, D);
          if (L > 1e-20) {
            const project = W => {
              const f = dot(W, D) / L;
              return W.map((x, k) => x - f * D[k]);
            };
            U = project(U);
            V = project(V);
            R = project(r);
          }
        }
        aa+=q.w*dot(U,U);ab+=q.w*dot(U,V);bb+=q.w*dot(V,V);ar+=q.w*dot(U,R);br+=q.w*dot(V,R);}
      const det=aa*bb-ab*ab,candidates=[[0,Math.max(0,br/(bb||1))],[Math.max(0,ar/(aa||1)),0]];
      if(det>1e-14*aa*bb){const a=(ar*bb-br*ab)/det,b=(br*aa-ar*ab)/det;if(a>=0&&b>=0)candidates.push([a,b]);}
      const energy=([a,b])=>aa*a*a+2*ab*a*b+bb*b*b-2*(ar*a+br*b);
      return candidates.reduce((best,q)=>energy(q)<energy(best)?q:best);
    }
    function project(cp,parameters){
      return S.map((q,i)=>{let u=parameters[i];const lo=i?(parameters[i-1]+u)*.5:0,hi=i+1<S.length?(u+parameters[i+1])*.5:1;
        for (let n = 0; n < 3; n++) {
          const s = 1 - u;
          let speed = 0, curvature = 0, numerator = 0;
          for (let k = 0; k < q.p.length; k++) {
            const a = cp[0][k], b = cp[1][k], c = cp[2][k], d = cp[3][k],
              r = s * s * s * a + 3 * s * s * u * b + 3 * s * u * u * c + u * u * u * d - q.p[k],
              v = 3 * (s * s * (b - a) + 2 * s * u * (c - b) + u * u * (d - c)),
              accel = 6 * (s * (c - 2 * b + a) + u * (d - 2 * c + b));
            speed += v * v;
            curvature += r * accel;
            numerator += r * v;
          }
          const den = speed + curvature;
          if (!(den > 1e-20)) break;
          const next=Math.max(lo,Math.min(hi,u-numerator/den));if(Math.abs(next-u)<1e-10)break;u=next;}return u;});
    }
    const energy=(cp,U)=>S.reduce((sum,q,i)=>{const r=sub(value(cp,U[i]),q.p);return sum+q.w*dot(r,r);},0);
    let lengths=seed?seed.map(x=>x/scale):solve();
    for(let pass=0;pass<iterations;pass++){
      const cp=make(...lengths),parameters=project(cp,S.map(q=>q.u));S.forEach((q,i)=>q.u=parameters[i]);
      const cost=energy(cp,parameters),next=solve(cp),step=next.map((x,k)=>x-lengths[k]),limit=Math.max(.1,...lengths)*.5;
      let fraction=Math.min(1,limit/Math.max(...step.map(Math.abs),1e-30)),accepted=false;
      for(let trial=0;trial<5;trial++,fraction*=.5){
        const candidate=lengths.map((x,k)=>x+fraction*step[k]),curve=make(...candidate),U=project(curve,parameters);
        if(energy(curve,U)<cost){lengths=candidate;S.forEach((q,i)=>q.u=U[i]);accepted=true;break;}
      }
      if(!accepted)break;
    }
    const cp=make(...lengths);let maxError=0,sum=0,weight=0;
    for(const q of S){const r=sub(value(cp,q.u),q.p),e=dot(r,r);maxError=Math.max(maxError,Math.sqrt(e)*scale);sum+=q.w*e;weight+=q.w;}
    return {cp:cp.map(p=>p.map((x,k)=>P0[k]+scale*x)),lengths:lengths.map(x=>x*scale),maxError,rmsError:scale*Math.sqrt(sum/(weight||1))};
  }
  return {gauss,jet,fit};
})(),G=(()=>{
  'use strict';
  const add=(a,b)=>[a[0]+b[0],a[1]+b[1]],sub=(a,b)=>[a[0]-b[0],a[1]-b[1]],mul=(a,s)=>[a[0]*s,a[1]*s];
  const dot=(a,b)=>a[0]*b[0]+a[1]*b[1],cross=(a,b)=>a[0]*b[1]-a[1]*b[0],length=a=>Math.hypot(a[0],a[1]);
  const unit=a=>{const l=length(a);return l>1e-30?mul(a,1/l):[0,0];},mix=(a,b,t)=>add(mul(a,1-t),mul(b,t)),dist=(a,b)=>length(sub(a,b));
  const area=P=>P.reduce((s,p,i)=>s+cross(p,P[(i+1)%P.length]),0)*.5;
  function value(c,t){const s=1-t;return [0,1].map(k=>s*s*s*c[0][k]+3*s*s*t*c[1][k]+3*s*t*t*c[2][k]+t*t*t*c[3][k]);}
  function deriv(c,t){const s=1-t;return [0,1].map(k=>3*(s*s*(c[1][k]-c[0][k])+2*s*t*(c[2][k]-c[1][k])+t*t*(c[3][k]-c[2][k])));}
  function second(c,t){return [0,1].map(k=>6*((1-t)*(c[2][k]-2*c[1][k]+c[0][k])+t*(c[3][k]-2*c[2][k]+c[1][k])));}
  function tangent(c,t){let d=deriv(c,t);if(length(d)>1e-13)return unit(d);
    d=second(c,t);if(t===1)d=mul(d,-1);if(length(d)>1e-13)return unit(d);
    d=add(sub(c[3],mul(c[2],3)),sub(mul(c[1],3),c[0]));return length(d)>1e-18?unit(d):unit(sub(c[3],c[0]));}
  function split(c, t) {
    const a = mix(c[0], c[1], t), b = mix(c[1], c[2], t), d = mix(c[2], c[3], t), e = mix(a, b, t), f =
      mix(b, d, t), g = mix(e, f, t);
    return [[c[0], a, e, g], [g, f, d, c[3]]];
  }
  function slice(c,a,b){if(b<a)return slice(c,b,a).reverse();if(b<1)c=split(c,b)[0];if(a>0)c=split(c,a/b)[1];return c.map(p=>p.slice());}
  const line=(a,b)=>[a.slice(),a.slice(),b.slice(),b.slice()];
  function flatten(cp,tol=1e-5){const out=[{p:cp[0],t:0}];
    function rec(c,a,b,depth){const d=sub(c[3],c[0]),l2=dot(d,d);let flat;
      if(l2<1e-28)flat=Math.max(...c.map(p=>dist(p,c[0])))<=tol;
      else {const u=dot(sub(c[1],c[0]),d)/l2,v=dot(sub(c[2],c[0]),d)/l2;
        flat=u>=-1e-12&&v<=1+1e-12&&u<=v+1e-12&&Math.max(Math.abs(cross(d,sub(c[1],c[0]))),Math.abs(cross(d,sub(c[2],c[0]))))<=tol*Math.sqrt(l2);}
      if(flat){out.push({p:c[3],t:b});return;}
      if(depth>=24)throw Error('Outline: cubic subdivision limit reached');
      if(out.length>32768)throw Error('Outline: curve sampling budget exceeded');
      const q=split(c,.5),m=(a+b)/2;rec(q[0],a,m,depth+1);rec(q[1],m,b,depth+1);
    }rec(cp,0,1,0);return out;
  }
  function edgeTrace(src,a,b){if(!src)return null;return {...src,t0:src.t0+(src.t1-src.t0)*a,t1:src.t0+(src.t1-src.t0)*b};}
  function arrangement(paths,rule='positive',stats={}){
    if (paths.length > 1) {
      const boxes = paths.map((p, i) => ({ i, min: [Infinity, Infinity], max: [-Infinity, -Infinity] }));
      for (let i = 0; i < paths.length; i++)
        for (const p of paths[i].p)
        for (let k = 0; k < 2; k++) {
        boxes[i].min[k] = Math.min(boxes[i].min[k], p[k]);
        boxes[i].max[k] = Math.max(boxes[i].max[k], p[k]);
      }
      const parent = boxes.map((_, i) => i),
        root = i => {
        while (parent[i] !== i) {
          parent[i] = parent[parent[i]];
          i = parent[i];
        }
        return i;
      },
        order = boxes.slice().sort((a, b) => a.min[0] - b.min[0]);
      for (let i = 0; i < order.length; i++)
        for (let j = i + 1; j < order.length && order[j].min[0] <= order[i].max[0] + 2e-11; j++)
        if (order[j].min[1] <= order[i].max[1] + 2e-11 && order[j].max[1] >= order[i].min[1] - 2e-11)
        parent[root(order[j].i)] = root(order[i].i);
      const groups = new Map();
      for (let i = 0; i < paths.length; i++) {
        const key = root(i);
        if (!groups.has(key)) groups.set(key, []);
        groups.get(key).push(paths[i]);
      }
      if (groups.size > 1) {
        stats.disjointGroups = (stats.disjointGroups || 0) + groups.size;
        return [...groups.values()].flatMap(group => arrangement(group, rule, stats));
      }
    }
    const eps=2e-11,edges=[],B=192,bins=Array.from({length:B},()=>[]);let low=Infinity,high=-Infinity;
    for(const path of paths)for(let i=0;i<path.p.length;i++){
      const a=path.p[i],b=path.p[(i+1)%path.p.length],d=sub(b,a),l=length(d);if(l<=eps)continue;
      edges.push({
          a,
          b,
          d,
          l,
          l2: l * l,
          loX: Math.min(a[0], b[0]),
          hiX: Math.max(a[0], b[0]),
          loY: Math.min(a[1], b[1]),
          hiY: Math.max(a[1], b[1]),
          cuts: [0, 1],
          trace: path.traces?.[i] || null
        });
      low=Math.min(low,a[1],b[1]);high=Math.max(high,a[1],b[1]);
    }
    if(!edges.length)return [];
    if(edges.length>50000)throw Error('Outline: boundary budget exceeded');
    const by=y=>Math.max(0,Math.min(B-1,Math.floor((y-low)/(high-low||1)*B)));
    for(const e of edges)for(let y=by(e.loY);y<=by(e.hiY);y++)bins[y].push(e);
    const filled=w=>rule==='evenodd'?(w&1)!==0:rule==='nonzero'?w!==0:w>0;
    function sideInside(p,n,side){let w=0;const round=32*Number.EPSILON,sgn=(v,d,e)=>Math.abs(v)>e?Math.sign(v):Math.sign(d);
      for(const e of bins[by(p[1])]){
        const margin=round*(Math.abs(p[1])+Math.abs(e.a[1])+Math.abs(e.b[1])+1);if(p[1]<e.loY-margin||p[1]>e.hiY+margin)continue;
        const ex=round*(Math.abs(p[0])+Math.abs(e.a[0])+Math.abs(e.b[0])+1);if(e.hiX<p[0]-ex)continue;
        const ya=p[1]-e.a[1],yb=p[1]-e.b[1],a=sgn(ya,side*n[1],margin),b=sgn(yb,side*n[1],margin);
        if(!((a>=0&&b<0)||(b>=0&&a<0)))continue;
        if(e.loX>p[0]+ex){w+=a>=0&&b<0?1:-1;continue;}
        const v = e.d[0] * (p[1] - e.a[1]) - e.d[1] * (p[0] - e.a[0]),
          ev = round * (Math.abs(e.d[0]) * (Math.abs(p[1]) + Math.abs(e.a[1])) + Math.abs(e.d[1]) * (Math.abs(
              p[0]
            ) + Math.abs(e.a[0])) + 1e-30), sg = sgn(v, side * cross(e.d, n), ev);
        if(a>=0&&b<0&&sg>0)w++;else if(b>=0&&a<0&&sg<0)w--;
      }return filled(w);
    }
    const cut=(e,t)=>{if(t>eps/e.l&&t<1-eps/e.l)e.cuts.push(t);},active=edges,sorted=active.slice().sort((a,b)=>a.loX-b.loX);let pairs=0,hits=0;
    for(let i=0;i<sorted.length;i++){const a=sorted[i];for(let j=i+1;j<sorted.length&&sorted[j].loX<=a.hiX+eps;j++){
      const b=sorted[j];if(b.loY>a.hiY+eps||b.hiY<a.loY-eps)continue;
      if(++pairs>16000000)throw Error('Outline: intersection budget exceeded');
      const den=cross(a.d,b.d),q=sub(b.a,a.a);
      if(Math.abs(den)>1e-13*a.l*b.l){const t=cross(q,b.d)/den,u=cross(q,a.d)/den;
        if(t>=-eps/a.l&&t<=1+eps/a.l&&u>=-eps/b.l&&u<=1+eps/b.l){cut(a,t);cut(b,u);if(t>eps/a.l&&t<1-eps/a.l&&u>eps/b.l&&u<1-eps/b.l)hits++;}}
      else if(Math.abs(cross(q,a.d))<=eps*a.l&&Math.abs(cross(sub(b.b,a.a),a.d))<=eps*a.l){
        cut(a,dot(q,a.d)/a.l2);cut(a,dot(sub(b.b,a.a),a.d)/a.l2);cut(b,dot(sub(a.a,b.a),b.d)/b.l2);cut(b,dot(sub(a.b,b.a),b.d)/b.l2);
      }
    }}
    const P=[],buckets=new Map(),segments=[],unique=new Map(),cell=eps*4;
    function vertex(p) {
      const last = P.length - 1;
      if (last >= 0 && P[last][0] === p[0] && P[last][1] === p[1])
        return last;
      const ix = Math.floor(p[0] / cell), iy = Math.floor(p[1] / cell);
      let best = cell * cell, id = -1;
      for (let x = ix - 1; x <= ix + 1; x++) {
        const column = buckets.get(x);
        if (!column) continue;
        for (let y = iy - 1; y <= iy + 1; y++) {
          const list = column.get(y);
          if (!list) continue;
          for (const k of list) {
            const dx = P[k][0] - p[0], dy = P[k][1] - p[1], d2 = dx * dx + dy * dy;
            if (d2 < best) {
              best = d2;
              id = k;
            }
          }
        }
      }
      if (id >= 0) return id;
      id = P.length;
      P.push(p);
      let column = buckets.get(ix);
      if (!column) buckets.set(ix, column = new Map());
      let list = column.get(iy);
      if (!list) column.set(iy, list = []);
      list.push(id);
      return id;
    }
    for(const e of active){const C=e.cuts.sort((a,b)=>a-b).filter((t,i,a)=>!i||t-a[i-1]>eps/e.l);
      for(let i=0;i+1<C.length;i++){const a=C[i],b=C[i+1],l=(b-a)*e.l;if(l<=eps)continue;
        const mid=add(e.a,mul(e.d,(a+b)/2)),n=[-e.d[1],e.d[0]],L=sideInside(mid,n,1),R=sideInside(mid,n,-1);if(L===R)continue;
        let u=vertex(add(e.a,mul(e.d,a))),v=vertex(add(e.a,mul(e.d,b)));if(u===v)continue;
        if(!L)[u,v]=[v,u];const key=Math.min(u,v)+':'+Math.max(u,v),prev=unique.get(key);
        if(prev!==undefined){if(segments[prev].a!==u)throw Error('Outline: inconsistent coincident boundary');continue;}
        unique.set(key,segments.length);segments.push({a:u,b:v,trace:edgeTrace(e.trace,L?a:b,L?b:a)});
      }
    }
    const outgoing=P.map(()=>[]),incoming=new Uint32Array(P.length);segments.forEach((e,i)=>{outgoing[e.a].push(i);incoming[e.b]++;});
    for (let i = 0; i < P.length; i++)
      if (outgoing[i].length !== incoming[i]) {
      const error = Error('Outline: numerical gap in planar arrangement');
      error.details = {
        rule,
        node: i,
        point: P[i],
        incoming: incoming[i],
        outgoing: outgoing[i].length,
        adjacent: segments.filter(e => e.a === i || e.b === i).map(
          e => ({ ...e, pa: P[e.a], pb: P[e.b] })
        )
      };
      throw error;
    }
    const next=new Int32Array(segments.length),tau=Math.PI*2;
    segments.forEach((e,i)=>{const a=P[e.a],b=P[e.b],back=Math.atan2(a[1]-b[1],a[0]-b[0]);let best=Infinity,jj=-1;
      for (const j of outgoing[e.b]) {
        const c = P[segments[j].b], turn = (back - Math.atan2(c[1] - b[1], c[0] - b[0]) + tau) % tau;
        if (turn < best) {
          best = turn;
          jj = j;
        }
      }
      next[i] = jj;
    });
    const seen=new Uint8Array(segments.length),loops=[];
    for(let seed=0;seed<segments.length;seed++){if(seen[seed])continue;const p=[],traces=[];let i=seed;
      do {
        if (i < 0 || seen[i]) throw Error('Outline: ambiguous contour walk');
        seen[i] = 1;
        const e = segments[i];
        p.push(P[e.a]);
        traces.push(e.trace);
        i = next[i];
      } while (i !== seed);
      function emit(a, t) {
        const at = new Map();
        for (let i = 0; i < a.length; i++) {
          const key = a[i][0] + ',' + a[i][1];
          if (at.has(key)) {
            const k = at.get(key);
            emit(a.slice(k, i), t.slice(k, i));
            emit(a.slice(0, k).concat(a.slice(i)), t.slice(0, k).concat(t.slice(i)));
            return;
          }
          at.set(key, i);
        }
        if(a.length>=3&&Math.abs(area(a))>eps*eps)loops.push({p:a,traces:t});}
      emit(p,traces);
    }
    stats.inputEdges = (stats.inputEdges || 0) + edges.length;
    stats.pairTests = (stats.pairTests || 0) + pairs;
    stats.crossings = (stats.crossings || 0) + hits;
    return loops;
  }
  function reversePath(q) {
    const n = q.p.length;
    return {
      p: q.p.slice().reverse(),
      traces: Array.from({ length: n }, (_, i) => edgeTrace(q.traces?.[(n - 2 - i + n) % n], 1, 0))
    };
  }
  function rawOffset(loop, delta, miterLimit = 4, source = null) {
    const p = loop.p, n = p.length, groups = [],
      normals = p.map((a, i) => {
        const u = unit(sub(p[(i + 1) % n], a));
        return [u[1], -u[0]];
      });
    const normalAt = (trace, end, fallback) => {
      const cp = source?.get(trace?.id)?.cp;
      if (!cp) return fallback;
      const t = Math.max(0, Math.min(1, end ? trace.t1 : trace.t0)), u =
        mul(tangent(cp, t), Math.sign(trace.t1 - trace.t0) || 1);
      return [u[1], -u[0]];
    };
    for(let i=0;i<n;i++){
      const prev = loop.traces?.[(i + n - 1) % n], next = loop.traces?.[i],
        a = normalAt(prev, true, normals[(i + n - 1) % n]), b = normalAt(next, false, normals[i]),
        si = cross(a, b),
        co = Math.max(-1, Math.min(1, dot(a, b))), q = p[i],
        smoothSample=prev&&next&&prev.id===next.id&&prev.kind==='curve'&&next.kind==='curve'&&Math.abs(prev.t1-next.t0)<1e-8;let g;
      if(smoothSample&&1+co>1e-8)g=[add(q,mul(add(a,b),delta/(1+co)))];
      else if(Math.abs(si)<1e-12&&co>0)g=[add(q,mul(b,delta))];
      else if(si*delta<0)g=[add(q,mul(a,delta)),q.slice(),add(q,mul(b,delta))];
      else if(1+co>=2/(miterLimit*miterLimit))g=[add(q,mul(add(a,b),delta/(1+co)))];
      else g=[add(q,mul(a,delta)),add(q,mul(b,delta))];
      groups.push(g);
    }
    const out={p:[],traces:[]};
    for (let i = 0; i < n; i++) {
      const g = groups[i], sid = loop.traces?.[i];
      for (let j = 0; j < g.length; j++) {
        out.p.push(g[j]);
        if (j + 1 < g.length)
          out.traces.push({
            id: 'join:' + (sid?.id ?? i), kind: g.length === 3 ? 'discard' : 'join', t0: 0, t1: 1,
            source: sid?.id ?? null
          });
        else out.traces.push(sid && { ...sid });
      }
    }
    return out;
  }
  function fitRun(points,tolerance,tan0=null,tan1=null){
    const result=[],tol2=tolerance*tolerance;
    function rec(P,A,B,depth){const chord=dist(P[0],P.at(-1));
      if (P.length === 2 || chord > 0 && P.every(p => Math.abs(
            cross(sub(P.at(-1), P[0]), sub(p, P[0]))
          ) <= chord * 1e-13)) {
        result.push({ cp: line(P[0], P.at(-1)), points: P, straight: true });
        return;
      }
      const lengths = [0];
      for (let i = 1; i < P.length; i++)
        lengths.push(lengths.at(-1) + dist(P[i], P[i - 1]));
      const total = lengths.at(-1);
      let U = lengths.map(s => s / (total || 1)), error = Infinity, splitIndex = (P.length / 2) | 0;
      A=A||unit(sub(P[1],P[0]));B=B||unit(sub(P.at(-2),P.at(-1)));
      for(let it=0;it<6;it++){
        let c00=0,c01=0,c11=0,x0=0,x1=0;
        for (let i = 0; i < P.length; i++) {
          const t = U[i], s = 1 - t, b0 = s * s * s, b1 = 3 * s * s * t, b2 = 3 * s * t * t,
            b3 = t * t * t,
            q = sub(P[i], add(mul(P[0], b0 + b1), mul(P.at(-1), b2 + b3))), v = mul(A, b1),
            w = mul(B, b2);
          c00 += dot(v, v);
          c01 += dot(v, w);
          c11 += dot(w, w);
          x0 += dot(v, q);
          x1 += dot(w, q);
        }
        const det=c00*c11-c01*c01;let a=det>1e-25?(x0*c11-x1*c01)/det:chord/3,b=det>1e-25?(x1*c00-x0*c01)/det:chord/3;
        if(a<chord*1e-6||b<chord*1e-6||a>total*2||b>total*2)a=b=chord/3;
        const cp=[P[0],add(P[0],mul(A,a)),add(P.at(-1),mul(B,b)),P.at(-1)];let E=0,k=1;
        for(let i=1;i+1<P.length;i++){const d=sub(value(cp,U[i]),P[i]),e=dot(d,d);if(e>E){E=e;k=i;}}
        if(E<=tol2){const fine=flatten(cp,tolerance*.4);let j=0;
          for (const { p } of fine) {
            let md = Infinity;
            for (let k = Math.max(0, j - 2); k + 1 < P.length; k++) {
              const v = sub(P[k + 1], P[k]), l2 = dot(v, v),
                t = Math.max(0, Math.min(1, dot(sub(p, P[k]), v) / (l2 || 1))),
                d = dist(p, add(P[k], mul(v, t)));
              if (d < md) {
                md = d;
                j = k;
              } else if (k > j + 4) break;
            }
            E = Math.max(E, md * md);
          }
        }
        if(E<error){error=E;splitIndex=k;}
        if(E<=tol2){result.push({cp,points:P,straight:false});return;}
        const V=U.slice();let monotone=true;
        for (let i = 1; i + 1 < P.length; i++) {
          const q = value(cp, U[i]), d = deriv(cp, U[i]), dd = second(cp, U[i]), v = sub(q, P[i]), den =
            dot(d, d) + dot(v, dd);
          if (Math.abs(den) > 1e-25) V[i] = Math.max(0, Math.min(1, U[i] - dot(v, d) / den));
          if (V[i] <= V[i - 1]) monotone = false;
        }
        if(!monotone)break;U=V;
      }
      if(depth>24)throw Error('Outline: cubic reconstruction budget exceeded');
      const k=Math.max(1,Math.min(P.length-2,splitIndex)),mid=unit(sub(P[Math.min(P.length-1,k+1)],P[Math.max(0,k-1)]));
      rec(P.slice(0,k+1),A,mul(mid,-1),depth+1);rec(P.slice(k),mid,B,depth+1);
    }rec(points,tan0,tan1,0);return result;
  }
  function reconstruct(loop,tolerance,source){
    const N = loop.p.length;
    if (N < 3) return null;
    const same = (a, b) => a && b && a.kind === b.kind && a.id === b.id &&
      Math.sign(a.t1 - a.t0) === Math.sign(b.t1 - b.t0) && Math.abs(a.t1 - b.t0) < .025;
    let start=0;for(let i=0;i<N;i++)if(!same(loop.traces[(i+N-1)%N],loop.traces[i])){start=i;break;}
    const groups=[];let group=null;
    for(let k=0;k<N;k++){const i=(start+k)%N,t=loop.traces[i],prev=k?loop.traces[(i+N-1)%N]:null;
      if (!group || !same(prev, t)) {
        group = { points: [loop.p[i]], traces: [], id: t?.id ?? null };
        groups.push(group);
      }
      group.points.push(loop.p[(i + 1) % N]);
      group.traces.push(t);
    }
    if (groups.length === 1 && dist(groups[0].points[0], groups[0].points.at(-1)) < 1e-13) {
      const g = groups.pop(), k = (g.points.length / 2) | 0;
      groups.push({ ...g, points: g.points.slice(0, k + 1), traces: g.traces.slice(0, k) },
        { ...g, points: g.points.slice(k), traces: g.traces.slice(k) }
      );
    }
    const pieces=[];
    for (const g of groups) {
      let a = null, b = null;
      const first = g.traces[0], last = g.traces.at(-1), src = source?.get(g.id),
        sourceRun = !!src && first?.kind !== 'join' && last?.kind !== 'join' &&
        g.traces.every(t => t && t.id === g.id && t.kind !== 'join' && t.kind !== 'discard');
      if(src&&first?.kind!=='join'){
        const sign=Math.sign(first.t1-first.t0)||1,t0=Math.max(0,Math.min(1,first.t0)),t1=Math.max(0,Math.min(1,last.t1));
        a=mul(tangent(src.cp,t0),sign);b=mul(tangent(src.cp,t1),-sign);
        if(!sourceRun){if(dot(a,sub(g.points[1],g.points[0]))<=0)a=null;if(dot(b,sub(g.points.at(-2),g.points.at(-1)))<=0)b=null;}
      }
      const exact = src && first?.kind === 'source' && first.t0 >= 0 &&
        first.t0 <= 1 && last.t1 >= 0 && last.t1 <= 1 && dist(g.points[0], value(src.cp, first.t0)) < 1e-11 &&
        dist(g.points.at(-1), value(src.cp, last.t1)) < 1e-11;
      let fs;
      if(exact)fs=[{cp:slice(src.cp,first.t0,last.t1),points:g.points,straight:false}];
      else if(sourceRun){
        const P=g.points,lengths=[0];for(let i=1;i<P.length;i++)lengths.push(lengths.at(-1)+dist(P[i],P[i-1]));const total=lengths.at(-1);
        const chord = sub(P.at(-1), P[0]),
          straight = P.every((p, i) => Math.abs(cross(chord, sub(p, P[0]))) <= length(chord) * 1e-12 &&
            (!i || dot(sub(p, P[i - 1]), chord) >= -1e-12 * dot(chord, chord)));
        let cp=line(P[0],P.at(-1));
        if (!straight && total > 0) {
          let at = 0;
          const samples = X.gauss.map(([t, w]) => {
              const s = t * total;
              while (at + 1 < P.length - 1 && lengths[at + 1] < s)
                at++;
              return {
                t, w,
                p: mix(P[at], P[at + 1], (s - lengths[at]) / (lengths[at + 1] - lengths[at] || 1))
              };
            });
          cp=X.fit(P[0],P.at(-1),a,b.map(x=>-x),samples).cp;}
        fs=[{cp,points:P,straight}];
      }else fs=fitRun(g.points,tolerance,a,b);
      for(const f of fs)pieces.push({...f,source:g.id,kind:first?.kind,sourceRange:[first?.t0??0,last?.t1??1]});
    }
    return {pieces,area:area(loop.p),polyline:loop.p};
  }
  const crossingFlattenCache=new WeakMap();
  function crossingPieces(loops,tolerance){
    const E=[];let id=0;
    for(let li=0;li<loops.length;li++){const loop=loops[li];for(let ci=0;ci<loop.pieces.length;ci++,id++){
      const f = loop.pieces[ci];
      let cached = crossingFlattenCache.get(f), p;
      if (cached && cached.cp === f.cp && cached.tolerance === tolerance)
        p = cached.points;
      else {
        p = flatten(f.cp, tolerance);
        crossingFlattenCache.set(f, { cp: f.cp, tolerance, points: p });
      }
      f._id = id;
      for (let i = 0; i + 1 < p.length; i++) {
        const a = p[i].p, b = p[i + 1].p, d = sub(b, a), l = length(d);
        if (l < 1e-12) continue;
        E.push({
            a, b, d, l, loX: Math.min(a[0], b[0]), hiX: Math.max(a[0], b[0]),
            loY: Math.min(a[1], b[1]), hiY: Math.max(a[1], b[1]), id, li, ci, seg: i
          });
      }
    }}
    const bad=new Set(),sort=E.sort((a,b)=>a.loX-b.loX),eps=2e-10;
    for(let i=0;i<sort.length;i++){const a=sort[i];for(let j=i+1;j<sort.length&&sort[j].loX<=a.hiX+eps;j++){
      const b=sort[j];if(b.loY>a.hiY+eps||b.hiY<a.loY-eps)continue;
      if(a.id===b.id&&Math.abs(a.seg-b.seg)<=1)continue;
      const den=cross(a.d,b.d);if(Math.abs(den)<1e-12*a.l*b.l)continue;
      const q=sub(b.a,a.a),t=cross(q,b.d)/den,u=cross(q,a.d)/den;
      if(t>eps/a.l&&t<1-eps/a.l&&u>eps/b.l&&u<1-eps/b.l){bad.add(a.id);bad.add(b.id);}
    }}return bad;
  }
  function compactInheritedRuns(loops,tolerance,source,mergeTolerance){
    if(!(Number.isFinite(mergeTolerance)&&mergeTolerance>0))return {loops,removed:0};
    const sameRange=(a,b)=>a&&b&&Math.abs(a[0]-b[0])<1e-12&&Math.abs(a[1]-b[1])<1e-12;
    const compatibleRange = (a, b) => {
      if (!a || !b) return false;
      if (sameRange(a, b)) return true;
      const sa = Math.sign(a[1] - a[0]), sb = Math.sign(b[1] - b[0]);
      return sa && sa === sb && Math.abs(a[1] - b[0]) < .08;
    };
    const compatible = (a, b) => a.source && a.source === b.source &&
      a.kind === b.kind && a.kind !== 'source' && source?.get(a.source) &&
      compatibleRange(a.sourceRange, b.sourceRange);
    let possible = false;
    outer: for (const l of loops)
      for (let i = 0; i + 1 < l.pieces.length; i++)
      if (compatible(l.pieces[i], l.pieces[i + 1])) {
      possible = true;
      break outer;
    }
    if(!possible)return {loops,removed:0};
    const candidate = loops.map(l => ({
          ...l,
          pieces: l.pieces.map(f => ({
                ...f, cp: f.cp.map(p => p.slice()), points: f.points.slice(),
                sourceRange: f.sourceRange && f.sourceRange.slice()
              }))
        }));
    let removed = 0;
    for (const l of candidate) {
      const out = [];
      for (let i = 0; i < l.pieces.length;) {
        const f = l.pieces[i];
        let j = i + 1, range = f.sourceRange && f.sourceRange.slice();
        while (j < l.pieces.length && compatible({ ...f, sourceRange: range }, l.pieces[j])) {
          if (!sameRange(range, l.pieces[j].sourceRange))
            range = [range[0], l.pieces[j].sourceRange[1]];
          j++;
        }
        if (j - i > 1 && f.source && source?.get(f.source) && range) {
          const P = [];
          for (let k = i; k < j; k++) {
            const pts = l.pieces[k].points;
            if (!P.length) P.push(...pts);
            else P.push(...pts.slice(1));
          }
          const src = source.get(f.source), sign = Math.sign(range[1] - range[0]) || 1,
            a = mul(tangent(src.cp, range[0]), sign), b = mul(tangent(src.cp, range[1]), -sign);
          let fit = null;
          try {
            fit = fitRun(P, mergeTolerance, a, b); } catch (_) {}
          if (fit?.length === 1 && (i > 0 || j < l.pieces.length)) {
            out.push({ ...fit[0], source: f.source, kind: f.kind, sourceRange: range });
            removed += j - i - 1;
            i = j;
            continue;
          }
        }
        for(let k=i;k<j;k++)out.push(l.pieces[k]);i=j;}l.pieces=out;}
    if(removed&&crossingPieces(candidate,Math.max(1e-9,tolerance*.1)).size)return {loops,removed:0};
    return {loops:candidate,removed};
  }
  function fitLoops(paths,tolerance,source,stats,mergeTolerance=0){let loops=paths.map(q=>reconstruct(q,tolerance,source)).filter(Boolean),refined=0;
    for(let pass=0;pass<12;pass++){
      const bad = crossingPieces(loops, Math.max(1e-9, tolerance * .1));
      if (!bad.size) {
        const compact = compactInheritedRuns(loops, tolerance, source, mergeTolerance);
        loops = compact.loops;
        stats.fitCompactions = compact.removed;
        stats.fitRefinements = refined;
        stats.inwardHandleShrinks = 0;
        return loops;
      }
      if(pass<3){
        const affected = loops.filter(l => l.pieces.some(f => bad.has(f._id))),
          records = new Map(),
          sampled = affected.map(l => {
            const p = [], traces = [];
            for (const f of l.pieces) {
              const id = records.size;
              records.set(id, f);
              const ss = flatten(f.cp, Math.max(1e-11, tolerance * .02));
              for (let i = 0; i + 1 < ss.length; i++) {
                p.push(ss[i].p);
                traces.push({ id, kind: 'source', t0: ss[i].t, t1: ss[i + 1].t });
              }
            }
            return { p, traces };
          });
        const cleaned=arrangement(sampled,'positive',stats).map(l=>{
          const groups=[];let start=0;for(let i=0;i<l.p.length;i++)if(l.traces[i].id!==l.traces[(i+l.p.length-1)%l.p.length].id){start=i;break;}
          for (let i = 0; i < l.p.length; i++) {
            const j = (start + i) % l.p.length, t = l.traces[j], last = groups.at(-1);
            if (last && last.id === t.id && Math.abs(last.b - t.t0) < 1e-8) {
              last.b = t.t1;
              last.end = l.p[(j + 1) % l.p.length];
            } else
              groups.push({ id: t.id, a: t.t0, b: t.t1, start: l.p[j], end: l.p[(j + 1) % l.p.length] });
          }
          if(groups.length===1){const g=groups.pop(),m=(g.a+g.b)*.5,q=value(records.get(g.id).cp,m);groups.push({...g,b:m,end:q},{...g,a:m,start:q});}
          const pieces = groups.map(g => {
              const f = records.get(g.id), cp = slice(f.cp, g.a, g.b), d0 = sub(g.start, cp[0]), d1 =
                sub(g.end, cp[3]);
              cp[0] = g.start;
              cp[1] = add(cp[1], d0);
              cp[2] = add(cp[2], d1);
              cp[3] = g.end;
              const r = f.sourceRange;
              return {
                ...f, cp, points: [g.start, g.end],
                sourceRange: r ? [r[0] + (r[1] - r[0]) * g.a, r[0] + (r[1] - r[0]) * g.b] : r,
                topologyTrimmed: true
              };
            });
          return {pieces,polyline:l.p,area:area(l.p)};
        });
        const first=loops.indexOf(affected[0]);loops=loops.filter(l=>!affected.includes(l));loops.splice(first,0,...cleaned);refined++;continue;
      }
      let changes=0;for(const l of loops){const p=[];for(const f of l.pieces){if(!bad.has(f._id)||f.points.length<=2){p.push(f);continue;}
        if(source?.has(f.source))throw Error('Outline: this offset cannot preserve its topology with one cubic per source span');
        const k = (f.points.length / 2) | 0;
        for (const points of [f.points.slice(0, k + 1), f.points.slice(k)])
          for (const q of fitRun(points, tolerance * Math.pow(.25, pass + 1)))
          p.push({ ...q, source: f.source, sourceRange: f.sourceRange });
        changes++;
        refined++;
      }l.pieces=p;}if(!changes)throw Error('Outline: intersecting output is below numerical tolerance');
    }throw Error('Outline: could not preserve the simple contour at working tolerance');
  }
  function refinePlanarOffsetFixedCubics(result,distance){
    const P = result?.prepared;
    if (!P?.source || !result?.loops?.length || !Number.isFinite(distance) ||
        result.stats?.fixedCubicMethod === 'analytic-normal-equations')
      return result;
    const delta=distance/P.scale,addS=(a,b,s=1)=>[a[0]+s*b[0],a[1]+s*b[1]];
    const point=(f,u)=>{const source=P.source.get(f.source),c=source?.cp,r=f.sourceRange;if(!c||!r)return null;
      const a = Math.max(0, Math.min(1, r[0])), b = Math.max(0, Math.min(1, r[1])),
        t = a + (b - a) * u, T = tangent(c, t), sg = Math.sign(r[1] - r[0]) || 1,
        q = value(c, t), d = source.open ? Math.abs(delta) : delta;
      return P.toWorld([q[0]+T[1]*sg*d,q[1]-T[0]*sg*d]);};
    const direction = (f, end) => {
      const c = P.source.get(f.source)?.cp, r = f.sourceRange;
      if (!c || !r) return null;
      const T = tangent(c, Math.max(0, Math.min(1, r[end ? 1 : 0]))), sg = Math.sign(r[1] - r[0]) || 1;
      return T.map(x => x * sg);
    };
    let fitted=0,snapped=0,maxError=0;
    const original = result.loops.map(l => l.pieces.map(f => f.cp.map(p => p.slice()))),
      snapTol = Math.max(result.stats?.fitTolerance || P.tol * P.scale, P.scale * 8e-6);
    for(const loop of result.loops){const pieces=loop.pieces;
      for(let i=0;i<pieces.length;i++){const a=pieces[i],b=pieces[(i+1)%pieces.length];if(a.kind==='source'||b.kind==='source')continue;
        const A=direction(a,true),B=direction(b,false),qa=point(a,1),qb=point(b,0);
        if(!A||!B||dot(A,B)<1-1e-8||!qa||!qb||dist(qa,qb)>snapTol||dist(a.cp[3],qa)>snapTol*5||dist(b.cp[0],qb)>snapTol*5)continue;
        const q=qa.map((x,k)=>(x+qb[k])*.5);a.cp[3]=q.slice();b.cp[0]=q.slice();snapped++;
      }
      for (const f of pieces) {
        if (f.kind === 'source' || f.topologyTrimmed) continue;
        const A = direction(f, false), B = direction(f, true), Q0 = point(f, 0), Q1 = point(f, 1);
        if (!A || !B || !Q0 || !Q1) continue;
        const P0=f.cp[0],P3=f.cp[3],chord=dist(P3,P0),tol=Math.max(snapTol*6,chord*2e-6),v0=sub(Q0,P0),v1=sub(P3,Q1),ext0=dot(v0,A),ext1=dot(v1,B);
        if(ext0<-tol||ext1<-tol||length(addS(v0,A,-ext0))>tol*2||length(addS(v1,B,-ext1))>tol*2)continue;
        const src = P.source.get(f.source).cp, D = sub(src[3], src[0]), L = length(D),
          straight = L > 1e-15 && src.every((q, i) => Math.abs(
            D[0] * (q[1] - src[0][1]) - D[1] * (q[0] - src[0][0])
          ) < 1e-12 * L && (!i || dot(sub(q, src[i - 1]), D) >= -1e-12 * L * L));
        if(straight){f.cp=[P0,addS(P0,sub(P3,P0),1/3),addS(P3,sub(P0,P3),1/3),P3];fitted++;continue;}
        const range=f.sourceRange.map(t=>Math.max(0,Math.min(1,t)));if(Math.abs(range[1]-range[0])<1e-12)continue;
        const base = slice(src, ...range),
          span = P.scale * base.slice(1).reduce((s, p, i) => s + dist(p, base[i]), 0),
          e0 = Math.max(0, ext0), e1 = Math.max(0, ext1), total = e0 + span + e1;
        if (!(total > 0)) continue;
        const samples=[],push=(p,s)=>samples.push({p,t:s/total,w:1});
        if(ext0>tol){for(const [t] of X.gauss.filter((_,i)=>i%4===0))push(addS(P0,A,ext0*t),ext0*t);push(Q0,e0);}
        for(const [t] of X.gauss)push(point(f,t),e0+span*t);
        if(ext1>tol){push(Q1,e0+span);for(const [t] of X.gauss.filter((_,i)=>i%4===0))push(addS(Q1,B,ext1*t),e0+span+ext1*t);}
        for(const q of samples)q.w=1+3*(2*q.t-1)**2;
        const seed=[dist(base[1],base[0])*P.scale+e0/3,dist(base[3],base[2])*P.scale+e1/3],fit=X.fit(P0,P3,A,B,samples,{seed});
        f.cp=fit.cp;maxError=Math.max(maxError,fit.maxError);fitted++;
      }
    }
    const crossings = () => {
      const loops = result.loops.map(l => ({ pieces: l.pieces.map(f => ({ cp: f.cp.map(P.toLocal) })) }));
      return { loops, bad: crossingPieces(loops, Math.max(1e-9, P.tol * .1)) };
    };
    const check=crossings();let rejected=0;
    for (let i = 0; i < check.loops.length; i++)
      if (check.loops[i].pieces.some(f => check.bad.has(f._id))) {
      result.loops[i].pieces.forEach((f, j) => f.cp = original[i][j]);
      rejected++;
    }
    if(rejected&&crossings().bad.size){result.loops.forEach((l,i)=>l.pieces.forEach((f,j)=>f.cp=original[i][j]));rejected=result.loops.length;}
    Object.assign(result.stats,
      {
        fixedCubicMethod: 'analytic-normal-equations',
        fixedCubicRefined: fitted,
        fixedCubicSnapped: snapped,
        fixedCubicProbeError: maxError,
        fixedCubicRejectedContours: rejected
      }
    );
    return result;
  }
  function prepare(paths,options={}){
    const P=paths.flatMap(p=>p.curves.flatMap(c=>c.cp));if(!P.length)throw Error('Outline: no curves');
    let lo = [Infinity, Infinity], hi = [-Infinity, -Infinity];
    for (const p of P)
      for (let k = 0; k < 2; k++) {
      if (!Number.isFinite(p[k])) throw Error('Outline: nonfinite curve');
      lo[k] = Math.min(lo[k], p[k]);
      hi[k] = Math.max(hi[k], p[k]);
    }
    const extent=Math.max(hi[0]-lo[0],hi[1]-lo[1]);if(!(extent>0))throw Error('Outline: collapsed input');
    const scale = 2 ** Math.ceil(Math.log2(extent)),
      origin = mix(lo, hi, .5).map(x => Math.floor(x / scale) * scale),
      toLocal = p => mul(sub(p, origin), 1 / scale), toWorld = p => add(origin, mul(p, scale)),
      src = new Map();
    const normalized = paths.map((p, pi) => ({
          ...p,
          curves: p.curves.map((c, ci) => {
              const id = c.id ?? pi + ':' + ci, q = { ...c, id, open: !p.closed, cp: c.cp.map(toLocal) };
              src.set(id, q);
              return q;
            })
        }));
    const tol=Math.max(2e-8,Math.min(1e-4,(options.fitTolerance||scale*2e-5)/scale)),sampleTolerance=tol*.2;
    const polylines = normalized.map(path => {
        const p = [], traces = [];
        for (const c of path.curves) {
          const ss = flatten(c.cp, sampleTolerance);
          for (let j = 0; j + 1 < ss.length; j++) {
            p.push(ss[j].p);
            traces.push({ id: c.id, kind: 'curve', t0: ss[j].t, t1: ss[j + 1].t });
          }
        }
        if (!path.closed) p.push(path.curves.at(-1).cp[3]);
        return { p, traces, closed: path.closed };
      });
    const stats={},closed=arrangement(polylines.filter(p=>p.closed),'evenodd',stats);
    return {paths:normalized,polylines,closed,source:src,scale,origin,toLocal,toWorld,tol,sampleTolerance,stats};
  }
  function offset(prepared,distance,options={}){
    const started=performance.now();if(!Number.isFinite(distance))throw Error('Outline: distance must be finite');
    const d=distance/prepared.scale,stats={...prepared.stats},raw=prepared.closed.flatMap(p=>{
      const offset=rawOffset(p,d,options.miterLimit||4,prepared.source);if(!(d>0&&area(p.p)<0))return [offset];
      const margin = Math.max(1e-10, prepared.sampleTolerance * 2),
        inside = q => {
        let w = 0, nearest = Infinity;
        for (let i = 0; i < p.p.length; i++) {
          const a = p.p[i], b = p.p[(i + 1) % p.p.length], v = sub(b, a), s =
            Math.max(0, Math.min(1, dot(sub(q, a), v) / (dot(v, v) || 1)));
          nearest = Math.min(nearest, dist(q, add(a, mul(v, s))));
          if (a[1] <= q[1] && b[1] > q[1] && cross(v, sub(q, a)) > 0)
            w++;
          else if (a[1] > q[1] && b[1] <= q[1] && cross(v, sub(q, a)) < 0)
            w--;
        }
        return w !== 0 && nearest >= d - margin;
      };
      return arrangement([reversePath(offset)],'positive',stats).filter(l=>{
        let centre = [0, 0], weight = 0;
        for (let i = 0; i < l.p.length; i++) {
          const a = l.p[i], b = l.p[(i + 1) % l.p.length], w = cross(a, b);
          centre = add(centre, mul(add(a, b), w));
          weight += 3 * w;
        }
        if (Math.abs(weight) > 1e-25 && inside(mul(centre, 1 / weight)))
          return true;
        return l.p.some((q,i)=>inside(mix(q,l.p[(i+1)%l.p.length],.5)));
      }).map(reversePath);
    });
    let paths=Math.abs(d)<1e-13?prepared.closed.map(p=>({...p,traces:p.traces.map(t=>({...t,kind:'source'}))})):arrangement(raw,'positive',stats);
    const ribbons=[];
    for(const p of prepared.polylines.filter(p=>!p.closed)){
      if(Math.abs(d)<1e-13)continue;
      const N=p.p.length,normals=p.p.slice(0,-1).map((a,i)=>{const u=unit(sub(p.p[i+1],a));return [-u[1],u[0]];}),groups=[];
      for(let i=0;i<N;i++){
        if(!i||i===N-1){groups.push([add(p.p[i],mul(normals[i?N-2:0],d))]);continue;}
        const a = normals[i - 1], b = normals[i], co = dot(a, b), si = cross(a, b),
          prev = p.traces?.[i - 1], next = p.traces?.[i],
          smoothSample = prev && next && prev.id === next.id && prev.kind === 'curve' &&
          next.kind === 'curve' && Math.abs(prev.t1 - next.t0) < 1e-8;
        if(smoothSample&&1+co>1e-8)groups.push([add(p.p[i],mul(add(a,b),d/(1+co)))]);
        else if(si*d>0)groups.push([add(p.p[i],mul(a,d)),p.p[i],add(p.p[i],mul(b,d))]);
        else if(1+co>=2/((options.miterLimit||4)**2))groups.push([add(p.p[i],mul(add(a,b),d/(1+co)))]);
        else groups.push([add(p.p[i],mul(a,d)),add(p.p[i],mul(b,d))]);
      }
      const off = { p: [], traces: [] };
      for (let i = 0; i < N; i++)
        for (let j = 0; j < groups[i].length; j++) {
        off.p.push(groups[i][j]);
        off.traces.push(j + 1 < groups[i].length ?
            { id: 'openjoin:' + i, kind: groups[i].length === 3 ? 'discard' : 'join', t0: 0, t1: 1 }:
            p.traces[Math.min(i, N - 2)]);
      }
      const points=p.p.concat(off.p.slice().reverse()),traces=p.traces.map(t=>({...t,kind:'source'})).concat([{id:'endcap',kind:'join',t0:0,t1:1}]);
      for(let i=off.p.length-2;i>=0;i--)traces.push(edgeTrace(off.traces[i],1,0));traces.push({id:'startcap',kind:'join',t0:0,t1:1});
      let r={p:points,traces};if(d<0)r=reversePath(r);ribbons.push(r);
    }
    if (ribbons.length) {
      const cleanRibbons = arrangement(ribbons, 'positive', stats);
      paths = paths.length ? arrangement(paths.concat(cleanRibbons), 'positive', stats) : cleanRibbons;
    }
    const inward = d < 0,
      mergeTolerance = inward ? Math.max(prepared.tol * 24,
      Math.min(Math.abs(d) * .063, prepared.tol * 172.8)
    ) : Math.max(prepared.tol * 24, Math.min(Math.abs(d) * .018, prepared.tol * 72));
    let loops=fitLoops(paths,prepared.tol,prepared.source,stats,mergeTolerance);
    stats.sourceMergeTolerance=mergeTolerance*prepared.scale;
    for (const l of loops) {
      l.localPieces = l.pieces;
      l.pieces = l.pieces.map(f => ({ ...f, cp: f.cp.map(prepared.toWorld) }));
      l.polyline = l.polyline.map(prepared.toWorld);
      l.area *= prepared.scale * prepared.scale;
    }
    stats.backend = 'offset-analytic-cubic-r48';
    stats.inputCurves = prepared.source.size;
    stats.outputCurves = loops.reduce((s, l) => s + l.pieces.length, 0);
    stats.outputContours = loops.length;
    stats.fitTolerance = prepared.tol * prepared.scale;
    stats.sampleTolerance = prepared.sampleTolerance * prepared.scale;
    stats.milliseconds = performance.now() - started;
    const result=refinePlanarOffsetFixedCubics({loops,stats,prepared},distance);stats.milliseconds=performance.now()-started;return result;
  }
  return {prepare,offset,arrangement,rawOffset,fitRun,flatten,value,deriv,tangent,split,slice,line,area,crossingPieces,fitLoops};
})();function _(e){const t=Math.hypot(e[0],e[1],e[2]);return t>0&&Number.isFinite(t)?e.map(e=>e/t):[0,0,0]}function W(e){const t=[0,0,0]
    ;
    return t[Math.abs(e[0]) <= Math.abs(e[1]) && Math.abs(e[0]) <= Math.abs(e[2]) ?
        0 : Math.abs(e[1]) <= Math.abs(e[2]) ? 1 : 2] = 1,
    _(y(e, t))
  }
  function J(e, t, n, r = null) {
    const s = e.vertices[t];
    if (!s || !n.length) return;
    const o = n.map(t => {
      const n = M(e.vertices[t.other], s), r = x(n), o = t.s[t.key] || [0, 0, 0], a = x(o), i =
        a > Math.max(1e-6, 1e-8 * r);
      return { q: t, usable: i, chord: _(n), direction: _(i ? o : n), length: i ? a : r / 3 }
  }).sort((e, t) => String(e.q.s.id).localeCompare(String(t.q.s.id)) ||
    e.q.side.localeCompare(t.q.side));
if (o.every(e => e.usable) && function(e) {
    const t = e.length;
    if (t < 2) return !0;
    if (2 === t) return v(e[0], e[1]) < 0 && x(y(e[0], e[1])) < 1e-13;
    const n = e[0]
      ;
      let r = [0, 0, 0];
      for (let s = 1; s < t; s++) {
        const t = y(n, e[s]);
        v(t, t) > v(r, r) && (r = t) }
      if (v(r, r) < 1e-20) return !1;
      if (r = _(r), e.some(e => Math.abs(v(r, e)) > 1e-13))
        return !1;
      const s = y(r, n), o = e.map(e => Math.atan2(v(e, s), v(e, n))).sort((e, t) => e - t), a =
        2 * Math.PI / t
      ;
      return o.every((e, n) => Math.abs((n + 1 < t ? o[n + 1] - e : o[0] + 2 * Math.PI - e) - a) < 1e-13)
    }(o.map(e => e.direction)))
    return;
  const a = o.length, i = r && o.find(e => e.q.s.id === r.segment && e.q.side === r.side)
    ;
    if (1 === a)
      return void (o[0].q.s[o[0].q.key] = b(o[0].direction, o[0].length));
    if (2 === a) {
      let e = i && v(i.direction, i.direction) > .5 ?
        b(i.direction, i === o[0] ? 1 : -1) : M(o[0].direction, o[1].direction);
      if (v(e, e) < 1e-20 && (e = M(o[0].chord, o[1].chord)),
      v(e, e) < 1e-20) {
      const t = o[0].direction, n = o.map(e => e.q.s["ha" === e.q.key ? "hb" : "ha"] || [0, 0, 0]);
      e = M(n[0], n[1]), e = M(e, b(t, v(e, t))),
      v(e, e) < 1e-20 && (e = W(v(t, t) > .5 ? t : [1, 0, 0]))
    }
    return e = _(e),
    o[0].q.s[o[0].q.key] = b(e, o[0].length),
      void (o[1].q.s[o[1].q.key] = b(e, -o[1].length))
    }
    const l = function(e) {
      const t = e.length, n = [0, 0, 0], r = [0, 0, 0, 0, 0, 0, 0, 0, 0];
      for (const r of e) for (let e = 0; e < 3; e++) n[e] += r[e] / t;
      for (const s of e) {
        const e = M(s, n)
        ;
        for (let n = 0; n < 3; n++) for (let s = 0; s < 3; s++) r[3 * n + s] += e[n] * e[s] / t
      }
      const s = function(e) {
        const t = e.slice(), n = [1, 0, 0, 0, 1, 0, 0, 0, 1];
        for (let e = 0; e < 12; e++) {
          let e = !1;
          for (const [r, s] of [[0, 1], [0, 2], [1, 2]]) {
            const o = t[3 * r + s]
          ;
          if (Math.abs(o) <= 1e-15 * Math.max(1, Math.abs(t[3 * r + r]) + Math.abs(t[3 * s + s])))
            continue;
          e = !0;
          const a = (t[3 * s + s] - t[3 * r + r]) / (2 * o), i = (a < 0 ? -1 : 1) / (Math.abs(a) +
              Math.hypot(1, a)), l = 1 / Math.hypot(1, i), c = i * l;
          t[3 * r + r] -= i * o, t[3 * s + s] += i * o, t[3 * r + s] = t[3 * s + r] = 0
          ;
          for (let e = 0; e < 3; e++) {
            if (e !== r && e !== s) {
              const n = t[3 * e + r], o = t[3 * e + s];
              t[3 * e + r] = t[3 * r + e] = l * n - c * o, t[3 * e + s] = t[3 * s + e] = c * n + l * o
            }
            const o = n[3 * e + r], a = n[3 * e + s];
            n[3 * e + r] = l * o - c * a, n[3 * e + s] = c * o + l * a
          }
        }
        if (!e) break
      }
      return [0, 1, 2].map(e => ({ value: t[3 * e + e],
        vector: [n[e], n[3 + e], n[6 + e]] })).sort((e, t) => e.value - t.value)
}(r), o = 1e-11 * Math.max(1, s[2].value), a = s.filter(e => e.value <= s[0].value + o);
let i = s[0].vector;
if (a.length > 1) {
  const r = e => a.reduce((t, n) => g(t, b(n.vector, v(e, n.vector))), [0, 0, 0]), s = [n]
        ;
        for (let n = 0; n < t; n++) s.push(y(e[n], e[(n + 1) % t]));
        let o = 0;
        for (const e of s) {
          const t = r(e), n = v(t, t);
          n > o + 1e-20 && (i = t, o = n) }
        o < 1e-20 && (i = r(W(e.find(e => v(e, e) > .5) || [1, 0, 0])),
          v(i, i) < 1e-20 && (i = a[0].vector))
      }
      return i = _(i),
      i[Math.abs(i[0]) >= Math.abs(i[1]) && Math.abs(i[0]) >= Math.abs(i[2]) ?
          0 : Math.abs(i[1]) >= Math.abs(i[2]) ? 1 : 2] < 0 ? b(i, -1) : i
    }(o.map(e => e.direction)), c = e => M(e, b(l, v(e, l)));
    for (const e of o)
      e.projected = c(e.direction),
    v(e.projected, e.projected) < 1e-20 && (e.projected = c(e.chord));
    let u = o.reduce((e, t) => v(t.projected, t.projected) > v(e, e) + 1e-14 ? t.projected : e,
      [0, 0, 0]
    );
    v(u, u) < 1e-20 && (u = W(l)), u = _(u);
    const h = _(y(l, u));
    for (const e of o)
      e.x = v(e.projected, u),
    e.y = v(e.projected, h), e.angle = Math.atan2(e.y, e.x);
    o.sort((e, t) => e.angle - t.angle || String(e.q.s.id).localeCompare(String(t.q.s.id)) ||
        e.q.side.localeCompare(t.q.side));
    const f = 2 * Math.PI / a;
    let d = 0, p = 0;
    for (let e = 0; e < a; e++) {
      const t = o[e], n = Math.cos(e * f), r = Math.sin(e * f);
      d += t.x * n + t.y * r, p += t.y * n - t.x * r
    }
    let m = Math.hypot(d, p) > 1e-14 ? Math.atan2(p, d) : o[0].angle;
    i && v(i.projected, i.projected) > 1e-20 && (m = i.angle - o.indexOf(i) * f);
    for (let e = 0; e < a; e++) {
      const t = o[e], n = m + e * f, r = g(b(u, Math.cos(n)), b(h, Math.sin(n)));
      t.q.s[t.q.key] = b(r, t.length)
    }
  }
  function ee(e) {
    let at = 0;
    for (let i = 1; i < e.length; i++) if (e[i] < e[at]) at = i;
    const a = [], b = [];
    for (let i = 0; i < e.length; i++) {
      a.push(e[(at + i) % e.length]);
      b.push(e[(at - i + e.length) % e.length]);
    }
    return [a.join('|'), b.join('|')].sort()[0]
  }
  function te(e, t) {
    let n = [];
    for (let r of t.edges) {
      let t = P(e, r.id);
      if (!t) continue;
      let s = r.reversed ? t.slice().reverse() : t;
      n.push(s[0], s[1], s[2])
    }
    return n
  }
  function ne(e) {
    if (e.length < 3) return null;
    let t = 0, n = 0, r = 0;
    for (let pass = 0; pass < 2; pass++) {
      t = n;
      r = 0;
      for (let i = 0; i < e.length; i++) {
        const d = A(e[t], e[i]);
        if (d > r) {
          r = d;
          n = i;
        }
      }
    }
    if (r < 1e-9) return null;
    const axis = M(e[n], e[t]);
    let normal = null, best = 0;
    for (const p of e) {
      const c = y(axis, M(p, e[t])), size = x(c);
      if (size > best) {
        best = size;
        normal = c;
      }
    }
    if (best < 1e-9) return null;
    normal = w(normal);
    let k = 0;
    for (let i = 1; i < 3; i++) if (Math.abs(normal[i]) > Math.abs(normal[k]))
      k = i;
    if (normal[k] < 0) normal = b(normal, -1);
    const origin = e.reduce((a, p) => g(a, p), [0, 0, 0]).map(v => v / e.length), u = w(axis), vv =
      w(y(normal, u));
    let error = 0;
    for (const p of e) error = Math.max(error, Math.abs(v(M(p, origin), normal)));
    const tolerance = Math.max(1e-7, 1e-6 * Math.max(r, 1));
    return { origin, normal, u, v: vv, maxError: error, tolerance, planar: error <= tolerance };
  }
  function re(e, t, n) {
    if (t.vertices.some(e => 2 !== (n.get(e) || []).length) || t.edges.length !== t.vertices.length)
      return null;
    let r = t.vertices.slice().sort()[0], s = [r], o = new Set, a = r, i = null
    ;
    for (; o.size < t.edges.length;) {
      let e = (n.get(a) || []).find(e => !o.has(e.sid) && e.other !== i) ||
        (n.get(a) || []).find(e => !o.has(e.sid));
      if (!e) return null;
      if (o.add(e.sid), i = a, a = e.other, a === r) break;
      s.push(a)
    }
    return a === r && o.size === t.edges.length ?
      function(e, t, n) {
      let r = [], used = new Set;
      for (let s = 0; s < t.length; s++) {
        let o = t[s], a = t[(s + 1) % t.length], i = (n.get(o) || []).find(
          e => e.other === a && !used.has(e.sid)
        );
        if (!i) return null;
        let l = e.segments[i.sid];
        used.add(i.sid);
        r.push({
        id: i.sid, from: o, to: a, reversed: l.a !== o })
  }
  return { id: "cell:" + ee(t), vertices: t.slice(), edges: r }
}(e, s, n) : null
}
function se(e) {
const t = function(e) {
  let t = new Map(Object.keys(e.vertices).map(e => [e, []]))
      ;
      for (let [n, r] of Object.entries(e.segments))
        !t.has(r.a) || !t.has(r.b) || (t.get(r.a).push({ sid: n, other: r.b }),
        t.get(r.b).push({ sid: n, other: r.a }));
      for (let e of t.values()) e.sort((e, t) => e.sid.localeCompare(t.sid));
      return t
    }(e), n = function(e, t) {
      let n = [], r = new Set;
      for (let e of t.keys()) {
        if (r.has(e) || !(t.get(e) || []).length) continue;
        let s = [], o = new Set, a = [e];
        for (r.add(e); a.length;) {
          let e = a.shift();
          s.push(e);
          for (let n of t.get(e) || [])
            o.add(n.sid), r.has(n.other) || (r.add(n.other),
          a.push(n.other))
      }
      n.push({ vertices: s, edges: [...o] })
    }
    return n
  }(0, t), r = [], s = [];
  for (const s of n) {
    const n = re(e, s, t);
    n && (n.sides = n.edges.map(e => [e]), n.plane = ne(te(e, n)), n.planar = !!n.plane?.planar, r.push(n))
  }
  let o = [];
  if (n.some(n => !re(e, n, t)))
    try {
      o = d.resolve(e).fills.map(t => {
          const n = t.loops.map(t => t.map(t => {
                const n = e.segments[t.edge];
                return {
                  id: n.id, from: t.reversed ? n.b : n.a, to: t.reversed ? n.a : n.b, reversed: t.reversed
                }
              })), r = n[0], s = r.map(e => e.from),
            o = {
            id: String(t.id), vertices: s, edges: r,
        sides: r.map(e => [e]), loops: n, planar: t.planar };
      return o.plane = t.planar ? ne(te(e, o)) : null, o
    }),
  o.length || s.push("cage cells unresolved")
} catch (e) {
  s.push(e.message) }
return {
  components: n.map(e => ({ vertices: e.vertices.slice(), edges: e.edges.slice()
  })), contours: r, planarContours: r.filter(e => e.planar), patchCells: o, warnings: s }
}
function oe(e, t) {
let n = S(e[0], e[1], t), r = S(e[1], e[2], t), s = S(e[2], e[3], t), o = S(n, r, t), a = S(r, s, t), i =
S(o, a, t);
return [[e[0], n, o, i], [i, a, s, e[3]]]
}
function ae(e) {
    let t = [], n = [], r = new Set(Object.keys(e.vertices)), s = new Set(Object.keys(e.segments)), o =
      new Set;
    for (let [n, r] of Object.entries(e.vertices))
      z(r) || t.push(`vertex ${n} is not finite`)
    ;
    for (let [n, s] of Object.entries(e.freeHandles || {}))
      r.has(n) || t.push(`free handles reference missing vertex ${n}`),
    (!s || !z(s.in) || !z(s.out)) && t.push(`vertex ${n} has invalid free handles`)
    ;
    for (let [n, s] of Object.entries(e.segments))
      (!r.has(s.a) || !r.has(s.b)) && t.push(`segment ${n} has missing endpoint`),
    s.a === s.b && t.push(`segment ${n} is a self loop`),
    (!z(s.ha) || !z(s.hb)) && t.push(`segment ${n} has invalid handles`),
    o.add(s.a),
    o.add(s.b);
    for (let e of r) o.has(e) || t.push(`vertex ${e} is orphaned`);
    for (let r of e.sequences) {
      if (!r.segments.length) {
        n.push(`sequence ${r.id} is empty`);
        continue }
      for (let e of r.segments)
        s.has(e) || t.push(`sequence ${r.id} references ${e}`)
      ;
      for (let n = 1; n < r.segments.length; n++) {
        let s = e.segments[r.segments[n - 1]], o = e.segments[r.segments[n]];
        s && o && s.b !== o.a && t.push(`sequence ${r.id} is discontinuous at ${n}`)
      }
      let o = e.segments[r.segments[0]], a = e.segments[r.segments[r.segments.length - 1]];
      o && r.first !== o.a && t.push(`sequence ${r.id} has invalid first point`),
      r.closed && o && a && a.b !== o.a && t.push(`sequence ${r.id} is not geometrically closed`)
    }
    let a = $(e)
    ;
    for (let e of a) {
      for (let t = 1; t < e.points.length; t++)
        k(e.points[t - 1].position, e.points[t].position, 1e-10) && n.push(
        `sequence ${e.id} has duplicate approximation points`
      )
      ;
      e.closed && e.points.length > 1 && k(e.points[0].position, e.points[e.points.length - 1].position,
        1e-10
      ) && t.push(`sequence ${e.id} duplicates its first approximation point`)
    }
    return {
      ok: 0 === t.length,
      errors: t,
      warnings: n,
      vertices: r.size,
segments:s.size,sequences:e.sequences.length,approximationPoints:a.reduce((e,t)=>e+t.points.length,0)}}const generatedCellPlans=new WeakMap;
function classifySurfaceCell(data,fill){
  if(fill.loops.length!==1||fill.loops[0].length!==4)return null;
  const edges = fill.loops[0].map(r => {
      const cp = P(data, r.edge);
      return r.reversed ? cp.reverse() : cp;
    }), sub = (a, b) => a.map((x, k) => x - b[k]), length = a => Math.hypot(...a),
    dot = (a, b) => a.reduce((s, x, k) => s + x * b[k], 0);
  if (fill.planar) {
    const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
      a[0] * b[1] - a[1] * b[0]
    ],
      directions = edges.map(e => sub(e[3], e[0]));
    if (edges.some((e, i) => e.some(p => length(cross(sub(p, e[0]), directions[i])) > Math.max(1e-30,
            dot(directions[i], directions[i])
          ) * 1e-10)))
      return null;
    const turns = directions.map((d, i) => cross(d, directions[(i + 1) % 4])), normal =
      turns.find(t => length(t) > 1e-16);
    if (!normal || turns.some(t => dot(t, normal) <= 0))
      return null;
    if (edges.every(cp => rt(cp[0], cp[3], sub(cp[1], cp[0]), sub(cp[2], cp[3]))))
      return { edges, mode: 1, base: 0, w: [0, 0, 1, 1], flat: true };
  }
  const translate = [0, 1].every(i => {
      const A = edges[i], B = edges[i + 2], D = sub(B[3], A[0]), scale =
        Math.max(length(D), length(sub(A[3], A[0])), 1e-30);
      return A.every((p, k) => length(sub(sub(B[3 - k], p), D)) <= scale * 1e-12);
    });
  if (translate) {
    if (!fill.planar && !([0, 1].some(i => {
            const line = edges[i], axis = sub(line[3], line[0]), l2 = dot(axis, axis);
            if (l2 < 1e-24 || line.some(p => length(sub(sub(p, line[0]),
                    axis.map(v => v * dot(sub(p, line[0]), axis) / l2)
                  )) > Math.sqrt(l2) * 1e-11))
              return false;
            const curve = edges[1 - i], scale = Math.max(length(sub(curve[3], curve[0])), Math.sqrt(l2), 1);
            return curve.every(p => Math.abs(dot(sub(p, curve[0]), axis)) <= scale * Math.sqrt(l2) * 1e-11);
          })))
      return null;
    return { edges, mode: 0, base: 0 };
  }
  if (!fill.planar) return null;
  function line(e) {
    const d = sub(e[3], e[0]), l2 = dot(d, d);
    if (l2 <= 1e-24) return null;
    const w = e.map(p => dot(sub(p, e[0]), d) / l2);
    if (w[1] < -1e-12 || w[2] > 1 + 1e-12 || w[2] < w[1] || e.some(
        (p, k) => length(sub(sub(p, e[0]), d.map(x => x * w[k]))) > Math.sqrt(l2) * 1e-10
      ))
      return null;
    return w;
  }
  for (let base = 0; base < 2; base++) {
    const a = line(edges[(base + 1) % 4]), b = line(edges[(base + 3) % 4].slice().reverse());
    if (a && b && a.every((x, k) => Math.abs(x - b[k]) < 1e-10))
      return { edges, mode: 1, base, w: a };
  }
  return null;
}
// Construction plans are transient. Editable cages keep only ordinary geometry.
const ConstructedSurface=(()=>{
 const capPlans=new Map;let capPlanBytes=0;
 const reverse=loop=>loop.slice().reverse().map(r=>({...r,reversed:!r.reversed}));
 function normal(data, loop) {
   const origin = data.vertices[data.segments[loop[0].edge].a], sum = [0, 0, 0], q = Math.sqrt(3 / 5);
   for (const ref of loop) {
     let cp = P(data, ref.edge);
     if (ref.reversed) cp = cp.slice().reverse();
     cp = cp.map(p => M(p, origin));
     for (const [t, weight] of [[(1 - q) / 2, 5 / 18], [.5, 4 / 9], [(1 + q) / 2, 5 / 18]]) {
       const c = y(T(cp, t), C(cp, t));
       for (let k = 0; k < 3; k++) sum[k] += weight * c[k];
     }
   }
   return sum;
 }
 function caps(data, loops, planar = true) {
   if (!loops.length) return null;
   if (!planar) return { planar: false, loops, surfaceKind: 'general' };
   const n = normal(data, loops[0]), axis = n.findIndex(v => Math.abs(v) > 1e-12);
   if (axis < 0) return null;
   const flip = n[axis] < 0;
   if (flip) loops = [reverse(loops[0]), ...loops.slice(1)];
   const outer = flip ? b(n, -1) : n;
   return {
     planar,
     planeNormal: outer,
     loops: loops.map((loop, i) => i && v(normal(data, loop), outer) > 0 ? reverse(loop) : loop),
     surfaceKind: planar ? 'planar' : 'general'
   };
 }
 function sourceCaps(profile, key = frameValueKey(profile)) {
   const cached = capPlans.get(key);
   if (cached) {
     capPlans.delete(key);
     capPlans.set(key, cached);
     return cached.fills;
   }
   const plan = d.resolve(profile);
   if (plan.diagnostics.candidateCapReached || plan.diagnostics.cycleSearchComplete === false)
     return null;
   const bytes = key.length * 2 + frameValueKey(plan.fills).length * 2;
   if (bytes <= 16 * 1024 * 1024) {
     capPlans.set(key, { fills: plan.fills, bytes });
     capPlanBytes += bytes;
     while (capPlanBytes > 16 * 1024 * 1024 || capPlans.size > 8) {
       const oldest = capPlans.keys().next().value;
       capPlanBytes -= capPlans.get(oldest).bytes;
       capPlans.delete(oldest);
     }
   }
   return plan.fills;
 }
 function mappedCaps(data, profile, map, source = sourceCaps(profile)) {
   if (!source) return null;
   const faces = [];
   for (const f of source) {
     const loops = [];
     for (const loop of f.loops) {
       const out = [];
       for (const ref of loop) {
         const mapped = map.get(ref.edge);
         if (!mapped) return null;
         out.push(...(ref.reversed ? reverse(mapped) : mapped));
       }
       loops.push(out);
     }
     const face = caps(data, loops, f.planar);
     if (!face) return null;
     faces.push(face);
   }
   return faces;
 }
 function ringCaps(data, profile, rings, source = sourceCaps(profile)) {
   if (!source) return null;
   const faces = [];
   for (const f of source) {
     const loops = [];
     for (const loop of f.loops) {
       const ids = new Set(loop.map(r => r.edge)), matches =
         rings.filter(r => r.sources.some(id => ids.has(id)));
       if (matches.length !== 1) return null;
       loops.push(matches[0].refs);
     }
     const face = caps(data, loops, f.planar);
     if (!face) return null;
     faces.push(face);
   }
   return faces;
 }
 function finish(data,input,family){
  const lo = [Infinity, Infinity, Infinity], hi = [-Infinity, -Infinity, -Infinity];
  for (const p of Object.values(data.vertices))
    for (let k = 0; k < 3; k++) {
    lo[k] = Math.min(lo[k], p[k]);
    hi[k] = Math.max(hi[k], p[k]);
  }
  const planarTolerance = 1e-7 * (Math.max(...hi.map((v, k) => v - lo[k])) || 1);
  const segmentIds = Object.keys(data.segments),
    edgeOrder = new Map(segmentIds.map((id, i) => [id, i])),
    vertexOrder = new Map(Object.keys(data.vertices).map((id, i) => [id, i])),
    faces = [], unique = new Set, incidence = new Map, normalCache = new Map;
  for (const source of input) {
    if (!source) return false;
    const loops = source.loops.map(l => l.filter(r => r && data.segments[r.edge]));
    if (loops.some(l => l.length < 2)) return false;
    const used = new Set;
    for (const loop of loops)
      for (let j = 0; j < loop.length; j++) {
      const ref = loop[j], edge = data.segments[ref.edge], next = loop[(j + 1) % loop.length],
        following = data.segments[next.edge];
      if (used.has(ref.edge) || (ref.reversed ? edge.a : edge.b) !== (next.reversed ? following.b : following.a))
        return false;
      used.add(ref.edge);
    }
   const key = [...used].sort().join('|');
   if (unique.has(key)) return false;
   unique.add(key);
   const plane = source.planar === undefined ? ne(loops.flatMap(l => l.flatMap(r => P(data, r.edge)))) : null,
     planar = source.planar ?? (!!plane && plane.maxError <= planarTolerance);
   if (!planar && (loops.length !== 1 || loops[0].length > 5))
     return false;
   if (!planar)
     for (const loop of loops) {
     let at = 0;
     for (let j = 1; j < loop.length; j++) {
       const edge = data.segments[loop[j].edge], first = data.segments[loop[at].edge];
       if (vertexOrder.get(loop[j].reversed ? edge.b : edge.a) < vertexOrder.get(
           loop[at].reversed ? first.b : first.a
         ))
         at = j;
     }
     if (at) loop.push(...loop.splice(0, at));
   }
   const face = {
     id: faces.length, planar, sides: loops[0].length, loops,
     surfaceKind: planar ? 'planar' : loops[0].length === 4 ? 'quad' : 'general', generated: true
   };
   if (source.grid) face.grid=source.grid;
   if (source.planeNormal) normalCache.set(face.id, source.planeNormal);
   faces.push(face);
   for (const loop of loops)
     for (const ref of loop) {
     if (!incidence.has(ref.edge)) incidence.set(ref.edge, []);
     incidence.get(ref.edge).push([face.id, ref.reversed ? 1 : 0]);
   }
  }
  if(!faces.length||[...incidence.values()].some(a=>a.length>2))return false;
  const adjacent = faces.map(() => []);
  for (const list of incidence.values())
    if (list.length === 2) {
    const [a, b] = list, parity = a[1] === b[1] ? 1 : 0;
    adjacent[a[0]].push([b[0], parity]);
    adjacent[b[0]].push([a[0], parity]);
  }
  const flips = new Int8Array(faces.length).fill(-1), components = [];
  for (let i = 0; i < faces.length; i++)
    if (flips[i] < 0) {
    const list = [], stack = [i];
    flips[i] = 0;
    while (stack.length) {
      const f = stack.pop();
      list.push(f);
      for (const [next, parity] of adjacent[f]) {
        const wanted = flips[f] ^ parity;
        if (flips[next] < 0) {
          flips[next] = wanted;
          stack.push(next);
        } else if (flips[next] !== wanted) return false;
      }
    }
    components.push(list);
  }
  const witness = face => {
    let best = null;
    for (const loop of face.loops)
      for (let i = 0; i < loop.length; i++) {
      const ref = loop[i], edge = data.segments[ref.edge], vertex = ref.reversed ? edge.b : edge.a,
        a = edgeOrder.get(ref.edge),
        b = edgeOrder.get(loop[(i + loop.length - 1) % loop.length].edge),
        score = [vertexOrder.get(vertex), Math.min(a, b), Math.max(a, b)];
      if (!best || score[0] < best[0] || score[0] === best[0] && (score[1] < best[1] ||
            score[1] === best[1] && score[2] < best[2]))
        best = score;
    }
    return best;
  };
  for (const component of components) {
    const candidates = component.filter(i => faces[i].planar), pool =
      candidates.length ? candidates : component;
    let seed = pool[0], best = witness(faces[seed]);
    for (const i of pool) {
      const score = witness(faces[i]);
      if (score[0] < best[0] || score[0] === best[0] && (score[1] < best[1] ||
            score[1] === best[1] && score[2] < best[2])) {
        seed = i;
        best = score;
      }
    }
    const face = faces[seed], loop = flips[seed] ? reverse(face.loops[0]) : face.loops[0];
    let flip = false;
    if (face.planar) {
      const cached = normalCache.get(seed),
        n = cached ? (flips[seed] ? b(cached, -1) : cached) : normal(data, loop),
        axis = n.findIndex(v => Math.abs(v) > 1e-12);
      if (axis < 0) return false;
      flip = n[axis] < 0;
    } else {
      let at = 0;
      for (let i = 1; i < loop.length; i++) {
        const a = data.segments[loop[i].edge], b = data.segments[loop[at].edge];
        if (vertexOrder.get(loop[i].reversed ? a.b : a.a) < vertexOrder.get(loop[at].reversed ? b.b : b.a))
          at = i;
      }
      flip = edgeOrder.get(loop[at].edge) > edgeOrder.get(loop[(at + loop.length - 1) % loop.length].edge);
    }
    if (flip) for (const i of component) flips[i] ^= 1;
  }
  faces.forEach((f,i)=>{if(flips[i])f.loops=f.loops.map(reverse);});
  // Preserve the ordinary Border rule using the already-known incidence graph.
  const keep = new Set(faces.map((_, i) => i));
  for (const component of components) {
    const pending = new Set(component), regions = [];
    while (pending.size) {
      const start = pending.values().next().value, region = [], stack = [start];
      pending.delete(start);
      while (stack.length) {
        const i = stack.pop();
        region.push(i);
        for (const loop of faces[i].loops)
          for (const ref of loop)
          if (!data.segments[ref.edge].boundary)
          for (const [j] of incidence.get(ref.edge))
          if (pending.delete(j)) stack.push(j);
      }
      regions.push(region);
    }
    if (regions.length > 1) {
      regions.sort((a, b) => b.length - a.length);
      const largest = new Set(regions[0].length > regions[1].length ? regions[0] : []);
      for (const i of component) if (!largest.has(i)) keep.delete(i);
    }
  }
  const fills = faces.filter((_, i) => keep.has(i));
  if (!fills.length) return false;
  for (const f of fills) {
    const quad = classifySurfaceCell(data, f);
    if (quad) {
      const { edges, ...descriptor }= quad;
      f.quad = descriptor;
      f.surfaceKind = quad.mode === 0 ? 'translation' : 'ruled';
    }
  }
  const counts = new Map;
  for (const f of fills)
    for (const loop of f.loops)
    for (const ref of loop) counts.set(ref.edge, (counts.get(ref.edge) || 0) + 1);
  const sourceClosed = segmentIds.every(id => incidence.get(id)?.length === 2),
    unresolvedBoundary = segmentIds.filter(id => data.segments[id].boundary && counts.get(id) === 2),
    discarded = faces.filter((_, i) => !keep.has(i)), kinds = {};
  for (const f of fills) kinds[f.surfaceKind] = (kinds[f.surfaceKind] || 0) + 1;
  generatedCellPlans.set(data,
    {
      status: sourceClosed && !discarded.length && !unresolvedBoundary.length ?
        'closed-candidate' : 'surface-open',
      sourceClosed,
      fills,
      holes: [],
      shell: faces,
      discarded,
      boundaryEdges: segmentIds.filter(id => counts.get(id) === 1),
      unusedEdges: segmentIds.filter(id => !counts.has(id)),
      diagnostics: {
        generatedFamily: family,
        generatedCells: fills.length,
        knownSurfaceKinds: kinds,
        cycleSearchComplete: true,
        candidateCapReached: false,
        selectionSearchComplete: true,
        forcedSelection: true,
        planarRule: 'even-odd',
        unresolvedBoundary,
        geometricIntersectionCheck: false
      }
    }
  );
  return true;
 }
 function boundaryCaps(data, faces) {
   const used = new Map, existing = new Set;
   for (const f of faces) {
     const ids = [];
     for (const loop of f.loops)
       for (const ref of loop) {
       if (!ref) continue;
       used.set(ref.edge, (used.get(ref.edge) || 0) + 1);
       ids.push(ref.edge);
     }
     existing.add(ids.sort().join('|'));
   }
   const ids = [...used].filter(([, n]) => n === 1).map(([id]) => id);
   if (!ids.length) return [];
   const selected = new Set(ids),
     segments = Object.fromEntries(Object.entries(data.segments).filter(([id]) => selected.has(id))),
     usedVertices = new Set(Object.values(segments).flatMap(e => [e.a, e.b])),
     vertices = Object.fromEntries(Object.entries(data.vertices).filter(([id]) => usedVertices.has(id))),
     plan = d.resolve({
       vertices, segments, sequences: [], approximation: data.approximation, freeHandles: {}
     });
   if (plan.diagnostics.candidateCapReached || plan.diagnostics.cycleSearchComplete === false)
     return null;
   return plan.fills.filter(f => {
       const refs = f.loops.flat(), edgeIds = new Set(refs.map(r => r.edge));
       if (existing.has([...edgeIds].sort().join('|')))
         return false;
       const boundary = new Set(refs.flatMap(r => {
             const e = data.segments[r.edge];
             return [e.a, e.b];
           }));
       return !Object.entries(data.segments).some(([id, e]) =>
           !edgeIds.has(id) && boundary.has(e.a) && boundary.has(e.b));
     }).map(f => caps(data, f.loops, f.planar)).filter(Boolean);
 }
 function extrusion(profile, data, copies, options = {}) {
   const source = sourceCaps(profile);
   if (!source) return;
   const faces = [];
   for (const copy of copies) {
     const count = copy.spans.length, levels = copy.profiles.length;
     for (let level = 0; level + 1 < levels; level++)
       for (let i = 0; i < count; i++)
       faces.push({
         loops: [
           [
             { edge: copy.profiles[level][i], reversed: false },
             { edge: copy.rails[((i + 1) % count) * (levels - 1) + level], reversed: false },
             { edge: copy.profiles[level + 1][i], reversed: true },
             { edge: copy.rails[i * (levels - 1) + level], reversed: true }
           ]
         ]
       });
   }
  for (const end of ['bottomEdges', 'topEdges']) {
    if (options[end === 'bottomEdges' ? 'startCap' : 'endCap'] === false)
      for (const copy of copies)
      for (const edge of copy[end]) data.segments[edge].boundary = true;
    const caps = ringCaps(data, profile,
      copies.map(copy => ({
            sources: copy.spans.map(s => s.source),
            refs: copy[end].map(edge => ({ edge, reversed: false }))
          })),
      source
    );
    if (!caps) return;
    faces.push(...caps);
  }
  finish(data, faces, 'extrude');
}
 function merge(parts, family) {
   const out = kt(parts), plans = parts.map(p => generatedCellPlans.get(p) || d.resolve(p));
   generatedCellPlans.set(out,
     {
       fills: plans.flatMap((p, i) => p.fills.map((f, j) =>
             ({
               ...f, id: 'source:' + i + ':' + j,
               loops: f.loops.map(l => l.map(r => ({ ...r, edge: 'c' + i + ':' + r.edge })))
             }))),
       diagnostics: {
         generatedFamily: family,
         independentSources: parts.length,
         cycleSearchComplete: plans.every(p => p.diagnostics.cycleSearchComplete),
         candidateCapReached: plans.some(p => p.diagnostics.candidateCapReached)
       }
     }
   );
   return out;
 }
 return {reverse,normal,caps,sourceCaps,mappedCaps,boundaryCaps,finish,extrusion,merge};
})();
const ie=A,le=(e,t)=>e.map((e,n)=>e+t[n]),ce=(e,t)=>e.map(e=>e*t),ue=(()=>{
    const e = (e, t) => e.map((e, n) => e - t[n]), t = (e, t) => e.map(e => e * t), n =
      e => Math.hypot(...e);
    function r(r, s, o, a = {}) {
      const i = s.flatMap(e => e.levels.flatMap(e => e.curves.flat())), c = i[0],
        u = i.reduce((max, p) => Math.max(max, n(e(p, c))), 1), h = Math.max(1e-9, 1e-10 * u)
      ;
      for (const e of s)
        e.pieces = e.cycle.edges.map((t, n) => ({
            ref: t, t0: 0, t1: 1, curves: e.levels.map(e => e.curves[n].map(e => e.slice()))
          })),
      e.levels.length > 1 && 2 === e.pieces.length && (e.pieces =
          e.pieces.flatMap(e => {
            const t = e.curves.map(e => oe(e, .5))
        ;
        return [0, 1].map(n => ({ ...e, t0: .5 * n, t1: .5 * (n + 1), curves: t.map(e => e[n]) }))
      }));
  const f = E(r.approximation), d = [];
  let p = 0, m = 0;
  for (const o of s) {
    o.rings = o.levels.map((t, s) => {
          const a = N(f, !0),
            i = o.pieces.map(e => F(f, e.curves[s][0])),
            l = o.pieces.map((t, o) => {
              const l = t.curves[s], c = i[o], d = i[(o + 1) % i.length];
              if (n(e(l[3], f.vertices[d])) > Math.max(h, 1e-7 * u))
                throw Error("Extrude profile has disconnected cubic pieces")
          ;
          const p = O(f, a, c, d, e(l[1], l[0]), e(l[2], l[3]));
          return f.segments[p].soft = !!r.segments[t.ref.id]?.soft, ot(r, t.ref.id, f, p), m++, p
        });
      return { vertices: i, edges: l }
    });
  const s = [];
  for (let i = 0; i < o.pieces.length; i++) {
    const c = N(f, !1)
          ;
          for (let u = 0; u + 1 < o.rings.length; u++) {
            const d = o.rings[u].vertices[i], m = o.rings[u + 1].vertices[i],
              g = f.vertices[d], M = f.vertices[m], b = e(M, g), v = o.levels[u],
              y = o.levels[u + 1];
            if (n(b) <= h) throw Error("Extrude generated a collapsed rail")
;let x=t(b,1/3),w=t(b,-1/3);const S="round"===a.startType&&v.inset>h&&y.inset<=h,A="round"===a.endType&&v.inset<=h&&y.inset>h;if(S||A){
          const n = S ? v.inset : y.inset, r = 4 / 3 * Math.tan(Math.PI / 8),
            s = e(e(S ? g : M, t(o.normal, S ? v.z : y.z)), e(S ? M : g, t(o.normal, S ? y.z : v.z)));
          S ? (x = t(s, -r), w = t(o.normal, -n * r)) : (x = t(o.normal, n * r), w = t(s, -r))
        }
        const k = O(f, c, d, m, x, w);
        f.segments[k].soft = !0,
          ot(r, o.pieces[i].ref.id, f, k),
          (S || A) && (f.segments[k].approximation = { angle: l(
                Math.round(+r.approximation?.angle || 10),
                1,
                180
              ) }),
          s.push(k),
          p++
        }
      }
      d.push({
          cycle: o.cycle.id,
          spans: o.pieces.map(e => ({ source: e.ref.id, reversed: e.ref.reversed, t0: e.t0,
        t1: e.t1 })), bottomEdges: o.rings[0].edges, topEdges: o.rings.at(-1).edges,
  profiles: o.rings.map(e => e.edges), rails: s })
}
const g = ae(f);
if (!g.ok) throw Error(g.errors.join("; "));
return st(f),
ConstructedSurface.extrusion(r, f, d, a),
{
data: f,
sourceTopology: o,
edgeCopies: d,
capEdges: [[], []],
      report: {
        backend: "extrude-contour-cage-r10",
        profileEdges: m,
        rails: p,
        capEdges: 0,
        capMode: "planar-even-odd",
        wallCells: s.reduce((e, t) => e + t.pieces.length * (t.rings.length - 1), 0),
        profileNodes: s.reduce((e, t) => e + t.pieces.length, 0),
      capSubdivisionPasses: 0 } }
}
function s(e) {
  const t = se(e), n = t.planarContours.filter(e => e.edges.length);
  if (!n.length)
    throw Error("Extrude needs at least one closed planar contour")
;if(t.contours.some(e=>!e.planar))throw Error("Extrude profile must be planar");return{topology:t,cycles:n}}return{build:function(e,o,options={}){
      if (!Array.isArray(o) || 3 !== o.length || !o.every(Number.isFinite))
        throw Error("Extrude offset must be a finite 3D vector");
      const { topology: a, cycles: i }= s(e), l = n(o),
        c = i.map(n => {
          const r = n.edges.map(t => {
              const n = P(e, t.id)
          ;
          return (t.reversed ? n.slice().reverse() : n).map(e => e.slice())
        });
      if (l > 1e-9 && Math.abs((s = n.plane.normal, a = o, s.reduce((e, t, n) => e + t * a[n], 0))) < 1e-9 * l)
        throw Error("Extrude offset lies in the profile plane");
      var s, a;
      return {
        cycle: n,
        normal: l > 1e-9 ? t(o, 1 / l) : n.plane.normal,
        levels: [
          { inset: 0, z: 0, curves: r },
          ...l > 1e-9 ? [
            {
              inset: 0, z: l,
              curves: r.map(e => e.map(e => ((e, t) => e.map((e, n) => e + t[n]))(e, o)))
            }
          ] : []
        ] }
    });
  return r(e, c, a, options)
}, compose: r, contours: s }
})();
function he(e, t, n = {}) {
    return ue.build(e, t, n)
  }
  const fe = 2 * Math.PI, de = Math.PI / 180;
  function pe(e) {
    let t = Number.isFinite(+e?.approximation) ?
      +e.approximation : Number.isFinite(+e?.subdivs) ? 360 / Math.max(3, +e.subdivs) : 10;
    return l(Math.round(t), 1, 180)
  }
  function me(e, t, n, r) {
    e = Math.max(0, +e || 0), t = Math.min(e, Math.max(0, +t || 0));
    let s = E({ angle: r }), o = .5 * Math.max(0, +n || 0), a = t > Math.max(1e-7, 1e-9 * e),
      i = (e, t = !1) => {
      let n = N(s, !0), r = t ? -1 : 1, a = .5522847498307936 * e, i = [];
      for (let t = 0; t < 4; t++) {
        let n = r * t * Math.PI / 2
        ;
        i.push(F(s, [Math.cos(n) * e, -o, Math.sin(n) * e]))
      }
      for (let e = 0; e < 4; e++) {
        let t = r * e * Math.PI / 2, o = r * (e + 1) * Math.PI / 2,
          l = [-Math.sin(t) * a * r, 0, Math.cos(t) * a * r],
          c = [Math.sin(o) * a * r, 0, -Math.cos(o) * a * r],
          u = O(s, n, i[e], i[(e + 1) % 4], l, c);
        s.segments[u].soft = !0
      }
      return i
    };
    const u = i(e), d = a ? i(t, !0) : null;
    const l = Object.keys(s.vertices), c = new Map;
    for (const e of l) {
      const t = s.vertices[e];
      c.set(e, F(s, [t[0], o, t[2]]))
    }
    for (const e of s.sequences.slice()) {
      const t = N(s, e.closed);
      for (const n of e.segments) {
        const e = s.segments[n], r = O(s, t, c.get(e.a), c.get(e.b), e.ha.slice(), e.hb.slice());
        s.segments[r].soft = !!e.soft
      }
    }
    for (const e of l) {
      const t = N(s, !1);
      O(s, t, e, c.get(e), [0, 0, 0], [0, 0, 0])
    }
    if (d && e - t > Math.max(1e-7, 1e-9 * e))
      for (let k = 0; k < 4; k++) {
      const m = d[(4 - k) % 4];
      O(s, N(s, !1), u[k], m, [0, 0, 0], [0, 0, 0]),
      O(s, N(s, !1), c.get(u[k]), c.get(m), [0, 0, 0], [0, 0, 0])
    }
    return s
  }
  const ge = Object.freeze({
      ISO7380: {
        label: "ISO 7380-1",
  head: "button", drive: "hex",
  rows: {
    M2: [2, 3.5, 1.3, 1.3, .6, .4],
    "M2.5": [2.5, 4.5, 1.5, 1.5, .8, .45],
    M3: [3, 5.7, 1.65, 2, 1.04, .5],
    M4: [4, 7.6, 2.2, 2.5, 1.3, .7],
    M5: [5, 9.5, 2.75, 3, 1.56, .8],
    M6: [6, 10.5, 3.3, 4, 2.08, 1],
    M8: [8, 14, 4.4, 5, 2.6, 1.25],
    M10: [10, 17.5, 5.5, 6, 3.12, 1.5],
    M12: [12, 21, 6.6, 8, 4.16, 1.75]
  } }, DIN7985: {
  label: "DIN 7985 H", head: "pan", drive: "ph",
  rows: {
    M2: [2, 4, 1.6, 2.3, 1.2, .4],
    "M2.5": [2.5, 5, 2, 2.7, 1.5, .45],
    M3: [3, 6, 2.4, 3.1, 1.85, .5],
    M4: [4, 8, 3.1, 4.6, 2.29, .7],
    M5: [5, 10, 3.8, 5.3, 3.02, .8],
    M6: [6, 12, 4.6, 6.8, 3.28, 1],
    M8: [8, 16, 6, 9, 4.43, 1.25],
    M10: [10, 20, 7.5, 10.2, 5.63, 1.5]
  } }, DIN6921: {
  label: "DIN 6921",
  head: "flange", drive: "external",
  rows: {
    M4: [4, 9.4, 4.4, 7, .8, .7],
    M5: [5, 11.8, 5.4, 8, 1, .8],
    M6: [6, 14.2, 6.6, 10, 1.1, 1],
    M8: [8, 18, 8.1, 13, 1.2, 1.25],
    M10: [10, 22.3, 9.2, 15, 1.5, 1.5],
    M12: [12, 26.6, 11.5, 16, 1.8, 1.75],
    M16: [16, 35, 14.4, 21, 2.4, 2]
  } }, DIN933: {
  label: "DIN 933",
  head: "hex",
  drive: "external",
  rows: {
    M3: [3, 0, 2, 5.5, 0, .5],
    M4: [4, 0, 2.8, 7, 0, .7],
    M5: [5, 0, 3.5, 8, 0, .8],
    M6: [6, 0, 4, 10, 0, 1],
    M8: [8, 0, 5.3, 13, 0, 1.25],
    M10: [10, 0, 6.4, 17, 0, 1.5],
    M12: [12, 0, 7.5, 19, 0, 1.75],
    M16: [16, 0, 10, 24, 0, 2],
    M20: [20, 0, 12.5, 30, 0, 2.5]
  } }, DIN965: {
  label: "DIN 965 H",
  head: "countersunk", drive: "ph",
  rows: {
    M2: [2, 3.8, 1.2, 2.2, 1, .4],
    "M2.5": [2.5, 4.7, 1.5, 2.5, 1.3, .45],
    M3: [3, 5.6, 1.65, 2.9, 1.6, .5],
    M4: [4, 7.5, 2.2, 4.4, 2.15, .7],
    M5: [5, 9.2, 2.5, 4.6, 2.35, .8],
    M6: [6, 11, 3, 6.6, 3.05, 1],
    M8: [8, 14.5, 4, 8.7, 4.15, 1.25],
    M10: [10, 18, 5, 9.6, 5.05, 1.5]
  } }, DIN7991: {
  label: "DIN 7991",
  head: "countersunk", drive: "hex",
  rows: {
    "M2.5": [2.5, 5, 1.5, 1.5, 1, .45],
    M3: [3, 6, 1.7, 2, 1.2, .5],
    M4: [4, 8, 2.3, 2.5, 1.8, .7],
    M5: [5, 10, 2.8, 3, 2.3, .8],
    M6: [6, 12, 3.3, 4, 2.5, 1],
    M8: [8, 16, 4.4, 5, 3.5, 1.25],
    M10: [10, 20, 5.5, 6, 4.4, 1.5],
    M12: [12, 24, 6.5, 8, 4.6, 1.75],
    M16: [16, 30, 7.5, 10, 5.3, 2]
  } }, DIN912: {
  label: "DIN 912",
  head: "cap", drive: "hex",
  rows: {
    M2: [2, 3.8, 2, 1.5, 1, .4],
    "M2.5": [2.5, 4.5, 2.5, 2, 1.1, .45],
    M3: [3, 5.5, 3, 2.5, 1.3, .5],
    M4: [4, 7, 4, 3, 2, .7],
    M5: [5, 8.5, 5, 4, 2.5, .8],
    M6: [6, 10, 6, 5, 3, 1],
    M8: [8, 13, 8, 6, 4, 1.25],
    M10: [10, 16, 10, 8, 5, 1.5],
    M12: [12, 18, 12, 10, 6, 1.75],
    M16: [16, 24, 16, 14, 8, 2],
    M20: [20, 30, 20, 17, 10, 2.5]
  } }, DIN7982: {
  label: "DIN 7982 C-H",
  head: "countersunk", drive: "ph", angle: 80, point: !0,
  rows: {
    "ST2.2": [2.2, 4.3, 1.3, 2.4, 1.1, .8],
    "ST2.9": [2.9, 5.5, 1.7, 3, 1.4, 1.1],
    "ST3.5": [3.5, 6.8, 2.1, 4.2, 1.8, 1.3],
    "ST4.2": [4.2, 8.1, 2.5, 4.7, 2.35, 1.4],
    "ST4.8": [4.8, 9.5, 3, 5.1, 2.6, 1.6],
    "ST5.5": [5.5, 10.8, 3.4, 6.8, 3.24, 1.8],
  "ST6.3": [6.3, 12.4, 3.8, 7.1, 3.62, 1.8] } } }),
Me = {
"ISO7380": {
"M2": [3, 4, 5, 6, 8, 10, 12],
"M2.5": [4, 5, 6, 8, 10, 12, 16],
"M3": [4, 5, 6, 8, 10, 12, 16, 20, 25, 30, 35, 40],
"M4": [5, 6, 8, 10, 12, 14, 16, 20, 22, 25, 30, 35, 40, 45, 50],
"M5": [6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 70, 75],
"M6": [6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 70, 80, 90],
"M8": [10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 90, 100],
"M10": [12, 14, 16, 18, 20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90],
"M12": [16, 20, 25, 30, 35, 40, 45, 50, 55, 60, 70, 90]
},
  "DIN7985": {
    "M2": [3, 4, 5, 6, 8, 10, 12, 16, 20],
    "M2.5": [4, 5, 6, 8, 10, 12, 16, 20, 25],
    "M3": [4, 5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 28, 30, 35, 40, 45, 50, 55, 60],
    "M4": [
      4, 5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 28, 30, 32, 35, 38, 40, 45, 50, 55, 60, 65, 70, 75, 80,
      90, 100
    ],
    "M5": [
      6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 28, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 90, 100
    ],
    "M6": [
      6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 28, 30, 32, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95,
      100
    ],
    "M8": [10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80],
    "M10": [16, 20, 25, 30, 35, 40, 45, 50, 60, 70, 80]
  },
  "DIN6921": {
    "M4": [8, 10, 12, 16, 20, 25],
    "M5": [10, 12, 16, 20, 25, 30],
    "M6": [12, 16, 20, 25, 30, 35, 40, 45, 50, 55, 60],
    "M8": [10, 12, 16, 20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75],
    "M10": [16, 20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 110],
    "M12": [20, 25, 30, 35, 40, 45, 50, 55, 60, 70, 80, 90, 100, 120, 200],
    "M16": [30, 35, 40, 50, 55, 60, 70, 80, 90, 100, 110, 130, 200]
  },
  "DIN933": {
    "M3": [4, 5, 6, 8, 10, 12, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50],
    "M4": [6, 8, 10, 12, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70],
    "M5": [
      6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 80, 90, 100
    ],
    "M6": [
      8, 10, 12, 14, 16, 18, 20, 22, 25, 27, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 90, 100, 110, 120,
      130, 140, 150
    ],
    "M8": [
      10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 90, 100, 110, 120, 130,
      140, 150, 160, 180, 200
    ],
    "M10": [
      12, 16, 18, 20, 22, 25, 28, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 100, 110, 120, 130,
      140, 150, 160, 170, 180, 200
    ],
    "M12": [
      16, 18, 20, 22, 25, 28, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 100, 110, 120, 130, 140,
      150, 160, 180, 200, 220, 240, 260, 280, 300
    ],
    "M16": [
      20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 100, 110, 120, 130, 140, 150, 160, 180,
      190, 200, 220, 240, 260, 280, 300
    ],
    "M20": [
      30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 90, 100, 110, 120, 130, 140, 150, 160, 180, 200
    ]
  },
  "DIN965": {
    "M2": [3, 4, 5, 6, 8, 10, 12, 16],
    "M2.5": [4, 5, 6, 8, 10, 12, 16, 20],
    "M3": [4, 5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 28, 30, 35, 40, 45, 50, 60],
    "M4": [
      5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 28, 30, 35, 40, 45, 50, 55, 60, 70, 80, 90, 100, 105
    ],
    "M5": [
      6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 28, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 90, 100
    ],
    "M6": [
      8, 10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 90, 100
    ],
    "M8": [10, 12, 14, 16, 18, 20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 80, 90, 100],
    "M10": [16, 20, 25, 30, 35, 40, 45, 50, 60, 70, 80]
  },
  "DIN7991": {
    "M2.5": [4, 5, 6, 8, 10, 12, 16],
    "M3": [4, 5, 6, 8, 10, 12, 14, 16, 18, 20, 25, 30, 35, 40, 45, 50, 60, 80],
    "M4": [5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 70],
    "M5": [
      6, 7, 8, 10, 11, 12, 14, 16, 18, 20, 22, 25, 28, 30, 35, 40, 45, 50, 55, 60, 70, 75, 80, 90, 100, 105
    ],
    "M6": [
      6, 8, 10, 11, 12, 13, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 90, 95, 100,
      110, 120, 125
    ],
    "M8": [
      8, 10, 11, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100,
      110, 120, 130, 140, 150
    ],
    "M10": [
      12, 16, 18, 20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100, 110, 120, 130, 135,
      140, 150, 160, 180, 190, 200, 250
    ],
    "M12": [
      13, 16, 20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 100, 110, 115, 120, 130, 135, 140,
      150, 160, 170, 180, 190, 200, 210
    ],
    "M16": [25, 30, 35, 40, 45, 50, 55, 60, 70, 80, 90, 100, 120]
  },
  "DIN912": {
    "M2": [3, 4, 5, 6, 8, 10, 12, 14, 16, 20],
    "M2.5": [4, 5, 6, 8, 10, 12, 14, 16, 18, 20, 25],
    "M3": [4, 5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 60, 70],
    "M4": [
      5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 28, 30, 35, 40, 45, 50, 55, 60, 65, 70, 80, 90, 100
    ],
    "M5": [
      6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100,
      110, 120, 130, 140, 150, 160, 170, 180, 200
    ],
    "M6": [
      6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100,
      110, 120, 125, 130, 140, 145, 150, 160, 165, 170, 175, 180, 200
    ],
    "M8": [
      8, 10, 12, 14, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100, 105,
      110, 115, 120, 125, 130, 140, 145, 150, 155, 160, 165, 170, 180, 185, 190, 200, 220
    ],
    "M10": [
      10, 12, 16, 18, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100, 105, 110,
      120, 125, 130, 140, 150, 160, 170, 180, 190, 195, 200, 210, 220, 230, 240, 260, 265, 280, 300
    ],
    "M12": [
      16, 20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100, 105, 110, 115, 120, 130,
      135, 140, 150, 160, 170, 180, 190, 200, 210, 220, 230, 240, 260, 280, 300
    ],
    "M16": [
      20, 22, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100, 105, 110, 120, 130, 140, 150,
      160, 170, 180, 190, 195, 200, 210, 220, 230, 240, 250, 260, 280, 300, 340
    ],
    "M20": [
      30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 90, 100, 110, 120, 130, 140, 150, 160, 180, 200
    ]
  },
  "DIN7982": {
    "ST2.2": [4.5, 6.5, 9.5, 13, 16, 19],
    "ST2.9": [6.5, 9.5, 13, 16, 19, 22, 25, 32, 38],
    "ST3.5": [6.5, 9.5, 13, 16, 19, 22, 25, 32, 38, 45, 50, 60, 70],
    "ST4.2": [9.5, 13, 16, 19, 22, 25, 32, 38, 45, 50, 55, 60, 70, 90],
    "ST4.8": [9.5, 13, 16, 19, 22, 25, 32, 38, 45, 50, 55, 60, 70, 80, 90, 100, 110, 120],
    "ST5.5": [13, 16, 19, 22, 25, 32, 38, 45, 50, 55, 60, 70, 80, 90, 100, 110, 120],
    "ST6.3": [13, 16, 19, 22, 25, 32, 38, 45, 50, 60, 70, 80, 90, 100, 110, 120]
  } };
function be(e) {
  return Object.keys(Me[e] || Me.DIN912) }
function ve(e) {
  const t = Me[e.standard] || Me.DIN912;
  return t[e.size] || t[Object.keys(t)[0]]
}
function ye(e) {
  "DIN7380" === e.standard && (e.standard = "ISO7380"),
ge[e.standard]||(e.standard="DIN912");const t=be(e.standard);t.includes(e.size)||(e.size=t.includes("M6")?"M6":t[0]);const n=ve(e),r=Number(e.length)
    ;
    return n.includes(r) ? e.length = r : e.length = n.reduce(
      (e, t) => Math.abs(t - (r || 20)) < Math.abs(e - (r || 20)) ? t : e,
      n[0]
    ),
    e
  }
  function xe(e, t = 1) {
    const n = .5 * e * t, r = .115 * e * t
    ;
    return Oe([
        [n, r], [r, r], [r, n], [-r, n], [-r, r], [-n, r], [-n, -r], [-r, -r], [-r, -n], [r, -n], [r, -r],
        [n, -r]
      ], !0)
  }
  const we = Object.freeze({
      M2: { d: 2, s: 4, h: 1.6 },
      "M2.5": { d: 2.5, s: 5, h: 2 },
      M3: { d: 3, s: 5.5, h: 2.4 },
      M4: { d: 4, s: 7, h: 3.2 },
      M5: { d: 5, s: 8, h: 4 },
      M6: { d: 6, s: 10, h: 5 },
      M8: { d: 8, s: 13, h: 6.5 },
      M10: { d: 10, s: 17, h: 8 },
  M12: { d: 12, s: 19, h: 10 }, M16: { d: 16, s: 24, h: 13 }, M20: { d: 20, s: 30, h: 16 },
  M24: { d: 24, s: 36, h: 19 } }),
Se = Object.freeze({
  "M2.5": { d: 2.5, s: 5, h: 3.8, m: 2 },
  M3: { d: 3, s: 5.5, h: 4, m: 2.4 },
  M4: { d: 4, s: 7, h: 5, m: 2.9 },
  M5: { d: 5, s: 8, h: 5, m: 3.2 },
  M6: { d: 6, s: 10, h: 6, m: 4 },
  M8: { d: 8, s: 13, h: 8, m: 5.5 },
  M10: { d: 10, s: 17, h: 10, m: 6.5 },
  M12: { d: 12,
  s: 19, h: 12, m: 8 }, M16: { d: 16, s: 24, h: 16, m: 10.5 }, M20: { d: 20, s: 30, h: 20, m: 14 },
M24: { d: 24, s: 36, h: 24, m: 15 } }),
Ae = Object.freeze({
M4: { d: 4, s: 7, h: 12 },
M5: { d: 5, s: 8, h: 15 },
M6: { d: 6, s: 10, h: 18 },
M8: { d: 8, s: 13, h: 24 },
M10: { d: 10, s: 17, h: 30 },
M12: { d: 12, s: 19, h: 36 },
M16: { d: 16, s: 24, h: 48 },
M20: { d: 20, s: 30, h: 60 },
M24: { d: 24, s: 36, h: 72 }
}),
ke = Object.freeze({
M3: { d: 3, s: 5.5, h: 4, flange: 8, c: .8 },
M4: { d: 4, s: 7, h: 4.65, flange: 10, c: .9 },
M5: { d: 5,
  s: 8, h: 5, flange: 11.8, c: 1 }, M6: { d: 6, s: 10, h: 6, flange: 14.2, c: 1.1 },
M8: { d: 8, s: 13, h: 8, flange: 17.9, c: 1.2 }, M10: { d: 10, s: 15, h: 10, flange: 21.8, c: 1.5 },
M12: { d: 12, s: 18, h: 12, flange: 26, c: 1.8 }, M16: { d: 16, s: 24, h: 16, flange: 34.5, c: 2.4 },
M20: { d: 20, s: 30, h: 20,
  flange: 42.8, c: 3 } }),
ze = Object.freeze({
M3: { d: 3, body: 4.9, L: 9.2, head: 8, K: .8, hole: 5.1, article: "0371103005" },
M4: { d: 4, body: 5.9, L: 9.7, head: 9, K: .8, hole: 6.1, article: "0371104006" },
M5: { d: 5, body: 6.9, L: 12, head: 10, K: 1, hole: 7.1, article: "0371105007" },
M6: { d: 6, body: 8.95, L: 14.5, head: 13, K: 1.5, hole: 9.1, article: "0371106009" },
  M8: { d: 8, body: 10.95, L: 17, head: 16, K: 1.5, hole: 11.1, article: "0371108011" },
  M10: { d: 10, body: 12.95, L: 19.5, head: 19, K: 2, hole: 13.1, article: "0371101013" },
  M12: { d: 12, body: 15.9, L: 25, head: 23, K: 2, hole: 16.1, article: "G371101216" } }),
qe = Object.freeze({
  M3: { d: 3, body: 4.9, L: 9.5, head: 7, K: 1.1, hole: 5 },
  M4: { d: 4, body: 5.95, L: 11, head: 8.2, K: 1.4, hole: 6.1, article: "0371304006" },
  M5: {
    d: 5,
  body: 6.95, L: 13, head: 9.6, K: 1.6, hole: 7.1, article: "0371305007" },
M6: { d: 6, body: 8.95, L: 16, head: 11.7, K: 1.6, hole: 9.1, article: "0371306009" },
M8: { d: 8, body: 10.95, L: 18.5, head: 13.5, K: 1.6, hole: 11.1, article: "0371308011" },
M10: {
  d: 10, body: 12.95, L: 22,
  head: 15.8, K: 1.6, hole: 13.1, article: "0371301013" },
M12: { d: 12, body: 15.9, L: 26.5, head: 19, K: 2, hole: 16 } }),
Ee = Object.freeze({
M4: { d: 4, body: 8, flange: 8, h: 10, article: "440410" },
M5: { d: 5, body: 10, flange: 10, h: 12, article: "440512" },
M6: { d: 6, body: 12, flange: 12, h: 12, article: "440612" },
M8: { d: 8, body: 14, flange: 14,
  h: 15, article: "440855" }, M10: { d: 10, body: 18.5, flange: 18.5, h: 20, article: "440120" } }),
Ie = Object.freeze({
"5/M3": { slot: 5, d: 3, w: 9.8, l: 10, h: 3.8, h1: .8, crown: 4.8, bevel: 1.2 },
"5/M4": { slot: 5, d: 4, w: 9.8, l: 10, h: 3.8, h1: .8, crown: 4.8, bevel: 1.2 },
"6/M3": { slot: 6, d: 3, w: 10, l: 10, h: 4.1, h1: .8, crown: 5.8, bevel: 1.5, article: "HNTT5-3" },
"6/M4": { slot: 6, d: 4, w: 10, l: 10, h: 4.1, h1: .8, crown: 5.8, bevel: 1.5, article: "HNTT5-4" },
"6/M5": {
  slot: 6, d: 5, w: 10, l: 10, h: 4.1, h1: .8, crown: 5.8, bevel: 1.5,
  article: "HNTT5-5" },
"8/M3": { slot: 8, d: 3, w: 15, l: 14, h: 6.3, h1: .8, crown: 7.8, bevel: 2, article: "HNTT6-3" },
"8/M4": { slot: 8, d: 4, w: 15, l: 14, h: 6.3, h1: .8, crown: 7.8, bevel: 2, article: "HNTT6-4" },
"8/M5": { slot: 8, d: 5, w: 15, l: 14, h: 6.3, h1: .8, crown: 7.8, bevel: 2, article: "HNTT6-5" },
"8/M6": {
  slot: 8, d: 6, w: 15, l: 14, h: 6.3, h1: .8, crown: 7.8, bevel: 2,
  article: "HNTT6-6" },
"10/M4": { slot: 10, d: 4, w: 19, l: 18, h: 8.5, h1: 1.2, crown: 9.8, bevel: 2.5 },
"10/M5": { slot: 10, d: 5, w: 19, l: 18, h: 8.5, h1: 1.2, crown: 9.8, bevel: 2.5 },
"10/M6": { slot: 10, d: 6, w: 19, l: 18, h: 8.5, h1: 1.2, crown: 9.8, bevel: 2.5 },
"10/M8": { slot: 10, d: 8, w: 19, l: 18, h: 8.5, h1: 1.2, crown: 9.8, bevel: 2.5 } }),
je = Object.freeze({
"6/M3": { slot: 6, d: 3, w: 8.5, l: 12, h: 3, h1: .9 },
"6/M4": { slot: 6, d: 4, w: 8.5, l: 12, h: 3, h1: .9 },
"6/M5": { slot: 6, d: 5, w: 8.5, l: 12, h: 3, h1: .9 },
"8/M5": { slot: 8, d: 5, w: 10.5, l: 16, h: 4.8, h1: 1 },
"8/M6": { slot: 8, d: 6, w: 10.5, l: 16,
  h: 4.8, h1: 1 }, "8/M8": { slot: 8, d: 8, w: 10.5, l: 16, h: 4.8, h1: 1 } }),
Fe = Object.freeze({
DIN125: Object.freeze({
    M2: { id: 2.2, od: 5, t: .3 },
    "M2.5": { id: 2.7, od: 6, t: .5 },
    M3: { id: 3.2, od: 7, t: .5 },
    M4: { id: 4.3, od: 9, t: .8 },
    M5: { id: 5.3, od: 10, t: 1 },
    M6: { id: 6.4, od: 12, t: 1.6 },
    M8: { id: 8.4, od: 16, t: 1.6 },
    M10: { id: 10.5, od: 20, t: 2 },
    M12: {
  id: 13, od: 24, t: 2.5 }, M16: { id: 17, od: 30, t: 3 }, M20: { id: 21, od: 37, t: 3 },
M24: { id: 25, od: 44, t: 4 } }),
DIN9021: Object.freeze({
"M2.5": { id: 2.7, od: 8, t: .8 },
M3: { id: 3.2, od: 9, t: .8 },
M4: { id: 4.3, od: 12, t: 1 },
M5: { id: 5.3, od: 15, t: 1.2 },
M6: { id: 6.4, od: 18, t: 1.6 },
M8: { id: 8.4, od: 24, t: 2 },
M10: { id: 10.5, od: 30, t: 2.5 },
M12: { id: 13, od: 37, t: 3 },
M16: { id: 17,
  od: 50, t: 3 }, M20: { id: 22, od: 60, t: 4 } }),
DIN6797J: Object.freeze({
"M2.5": { id: 2.7, od: 5.5, t: .4, e: .8, teeth: 6 },
M3: { id: 3.2, od: 6, t: .4, e: .8, teeth: 6 },
M4: { id: 4.3, od: 8, t: .5, e: 1.2, teeth: 8 },
M5: { id: 5.3, od: 10, t: .6, e: 1.2, teeth: 8 },
M6: { id: 6.4, od: 11, t: .7, e: 1.4, teeth: 8 },
M8: { id: 8.4, od: 15, t: .8, e: 1.6, teeth: 8 },
M10: { id: 10.5, od: 18,
  t: .9, e: 1.8, teeth: 9 }, M12: { id: 13, od: 20.5, t: 1, e: 2, teeth: 10 },
M16: { id: 17, od: 26, t: 1.2, e: 2.4, teeth: 12 }, M20: { id: 21, od: 33, t: 1.4, e: 2.8, teeth: 12 } }),
DIN127A: Object.freeze({
M2: { id: 2.1, od: 4.4, b: .9, t: .5, h: 1.2 },
"M2.5": { id: 2.6, od: 5.1, b: 1, t: .6, h: 1.45 },
M3: { id: 3.1, od: 6.2, b: 1.3, t: .8, h: 2 },
M4: { id: 4.1, od: 7.6, b: 1.5, t: .9, h: 2.3 },
M5: { id: 5.1, od: 9.2, b: 1.8, t: 1.2, h: 2.95 },
M6: { id: 6.1,
  od: 11.8, b: 2.5, t: 1.6, h: 3.9 }, M8: { id: 8.1, od: 14.8, b: 3, t: 2, h: 5 },
M10: { id: 10.2, od: 18.1, b: 3.5, t: 2.2, h: 5.45 }, M12: { id: 12.2, od: 21.1, b: 4, t: 2.5, h: 6.3 },
M16: { id: 16.2, od: 27.4, b: 5, t: 3.5, h: 8.5 }, M20: { id: 20.2, od: 33.6, b: 6, t: 4, h: 9.6 } }) });
function Ne(e, t = 4, n = !1) {
e = Math.max(0, +e || 0),
    t = Math.max(3, Math.round(t));
    const r = n ? -1 : 1, s = r * fe / t, o = 4 / 3 * Math.tan(Math.abs(s) / 4) * e, a = [], i = [];
    for (let n = 0; n < t; n++) {
      const t = n * s, l = (n + 1) * s;
      a.push([Math.cos(t) * e, Math.sin(t) * e]),
      i.push([
          [-Math.sin(t) * o * r, Math.cos(t) * o * r], [Math.sin(l) * o * r, -Math.cos(l) * o * r]
        ])
    }
    return { points: a, handles: i, soft: !0 }
  }
  function Oe(e, t = !1) {
    return {
      points: (t ? e.slice().reverse() : e).map(e => [+e[0], +e[1]]), handles: null, soft: !1
    }
  }
  function Pe(e, t = 6) {
    const n = Math.max(0, +e || 0) / Math.sqrt(3), r = [];
    for (let e = 0; e < t; e++) {
      const s = fe * e / t;
      r.push([Math.cos(s) * n, Math.sin(s) * n])
    }
    return Oe(r)
  }
  function Te(e, t, n) {
    const r = N(e, !0), s = t.points.map(t => F(e, [t[0], n, t[1]])), o = s.length;
    for (let n = 0; n < o; n++) {
      const a = t.handles?.[n],
        i = a ? [a[0][0], 0, a[0][1]] : [0, 0, 0],
        l = a ? [a[1][0], 0, a[1][1]] : [0, 0, 0], c = O(e, r, s[n], s[(n + 1) % o], i, l);
      t.soft && (e.segments[c].soft = !0)
    }
    return s
  }
  function Ce(e, t, n) {
    for (let r = 0; r < Math.min(t.length, n.length); r++)
      O(e, N(e, !1), t[r], n[r], [0, 0, 0], [0, 0, 0])
  }
  function Ve(e, t, n) {
    O(e, N(e, !1), t, n, [0, 0, 0], [0, 0, 0]) }
  function De(e, t, n, r) {
    if (!e.length) return null;
    const s = E({ angle: r }), o = []
    ;
    for (const t of e) o.push(Te(s, t.desc, t.y));
    for (let t = 0; t + 1 < o.length; t++)
      Math.abs(e[t + 1].y - e[t].y) > 1e-10 && Ce(s, o[t], o[t + 1]);
    const a = t || Ne(0, 4, !0), i = n || a;
    return a.points?.length && Ce(s, Te(s, a, e[0].y), Te(s, i, e.at(-1).y)), s
  }
  function Be(e, t, n, r) {
    const s = Math.max(0, +n || 0), o = Ne(.5 * Math.max(0, +t || 0), 4, !0);
    return De([{ y: 0, desc: e }, { y: s, desc: e }], o, o, r)
  }
  function Re(e, t, n = !1) {
    const r = .5 * Math.max(0, +e || 0), s = .5 * Math.max(0, +t || 0);
    if (n) {
      const e = Math.min(.28 * r, .48 * s)
      ;
      return Oe([[r, 0], [r - e, s], [0, s], [-r + e, s], [-r, 0], [-r + e, -s], [0, -s], [r - e, -s]])
    }
    return Oe([[r, s], [-r, s], [-r, -s], [r, -s]])
  }
  function Le(e, t, n) {
    if (t) {
      const t = Re(e.l, e.w, !0), r = Re(.72 * e.l, Math.max(e.d + 1, .88 * e.slot), !0), s =
        Ne(e.d / 2, 4, !0);
      return De([{
y:0,desc:t},{y:e.h1,desc:t},{y:e.h1,desc:r},{y:e.h,desc:r}],s,s,n)}const r=E({angle:n
  }), s = e.w / 2, o = (e.crown || e.slot - .2) / 2, a = e.bevel || 1.5, i = e.h - e.h1,
  l = [
  [-s + a, 0], [s - a, 0], [s, a], [s, i], [o, i], [o, e.h], [-o, e.h], [-o, i], [-s, i], [-s, a]
],
  c = [-e.l / 2, e.l / 2].map(e => function(e, t) {
    const n = N(e, !0), r = t.map(t => F(e, [t[0], t[1], t[2]]))
      ;
      for (let t = 0; t < r.length; t++)
        O(e, n, r[t], r[(t + 1) % r.length], [0, 0, 0], [0, 0, 0]);
      return r
    }(r, l.map(([t, n]) => [e, n, t])));
  Ce(r, ...c);
  const u = Ne(e.d / 2, 4, !0), h = Te(r, u, 0), f = Te(r, u, e.h);
  return Ce(r, h, f), r
}
function He(e) {
    return "rivet" === e ? Object.keys(ze).sort((a, b) => +a.slice(1) - +b.slice(1)) :
      "rivet_csk" === e ? Object.keys(qe) : "high" === e ?
      Object.keys(Ae) : "flange" === e ? Object.keys(ke) :
      "nyloc" === e ? Object.keys(Se) : "insert" === e ?
      Object.keys(Ee) : "tslide" === e ? Object.keys(Ie) : "tswivel" === e ? Object.keys(je) : Object.keys(
      we
    )
}function Ue(e){return Object.keys(Fe[e]||Fe.DIN125)}function Ze(e,t){let n,r="cube"===e?10:pe(t);if("cube"===e)n=function(){let e=E({angle:5}),t={}
      ;
      for (let n of [-1, 1])
        for (let r of [-1, 1])
        for (let s of [-1, 1]) t[`${n},${r},${s}`] = F(e, [500 * n, 500 * r, 500 * s]);
      let n = new Map,
        r = (r, s) => {
        let o = [r, s].sort().join("|");
        if (n.has(o)) return n.get(o);
        let a = N(e, !1), i = O(e, a, t[r], t[s]);
        return n.set(o, i), i
    },
      s = [
      ["-1,-1,-1", "1,-1,-1", "1,1,-1", "-1,1,-1"],
      ["-1,-1,1", "-1,1,1", "1,1,1", "1,-1,1"],
      ["-1,-1,-1", "-1,-1,1", "1,-1,1", "1,-1,-1"],
      ["-1,1,-1", "1,1,-1", "1,1,1", "-1,1,1"],
      ["-1,-1,-1", "-1,1,-1", "-1,1,1", "-1,-1,1"],
      ["1,-1,-1", "1,-1,1", "1,1,1", "1,1,-1"]
    ]
      ;
      for (let e of s) for (let t = 0; t < 4; t++) r(e[t], e[(t + 1) % 4]);
      return e
    }(),
    function(e, t, n = t, r = t) {
      for (let s of Object.values(e.vertices))
        s[0] *= t, s[1] *= n, s[2] *= r;
      for (let s of Object.values(e.segments))
        s.ha[0] *= t, s.ha[1] *= n, s.ha[2] *= r, s.hb[0] *= t,
      s.hb[1] *= n, s.hb[2] *= r
    }(n, ...["sizeX", "sizeY", "sizeZ"].map(e => Math.max(0, +(t[e] ?? t.size) || 0) / 1e3));
    else if ("sphere" === e)
      n = function(e, t) {
      let n = E({ angle: t }),
        r = (t, r) => {
        let s = N(n, !0), o = .5522847498307936 * e, a = [], i = [];
        for (let s = 0; s < 4; s++) {
          let l = s * Math.PI / 2, c = Math.cos(l), u = Math.sin(l);
          a.push(F(n, [e * (t[0] * c + r[0] * u), e * (t[1] * c + r[1] * u), e * (t[2] * c + r[2] * u)])),
          i.push([o * (-t[0] * u + r[0] * c), o * (-t[1] * u + r[1] * c), o * (-t[2] * u + r[2] * c)])
        }
        for (let e = 0; e < 4; e++) {
          let t = O(n, s, a[e], a[(e + 1) % 4], i[e], i[(e + 1) % 4].map(e => -e));
          n.segments[t].soft = !0
        }
      };
      return r([1, 0, 0], [0, 1, 0]),
      r([1, 0, 0], [0, 0, 1]),
      r([0, 1, 0], [0, 0, 1]),
      function(e, t = null) {
        let n = Object.keys(e.vertices), r = n.flatMap(t => e.vertices[t] || []),
          s = Math.max(1,
          function(e, t = 1) {
            let n = t;
            for (let t of e) Number.isFinite(+t) && Math.abs(+t) > n && (n = Math.abs(+t));
            return n
      }(r)),
      o = Math.max(1e-8, Number.isFinite(+t) ? +t : 1e-9 * s), a = 1 / o, i = new Map,
      l = new Map, c = (e, t, n) => `${e}|${t}|${n}`;
    for (let t of n) {
      let n = e.vertices[t], r = Math.floor(n[0] * a), s = Math.floor(n[1] * a), u = Math.floor(n[2] * a), h =
        null
          ;
          for (let t = -1; t <= 1 && !h; t++)
            for (let a = -1; a <= 1 && !h; a++)
            for (let l = -1; l <= 1 && !h; l++) {
            let f = i.get(c(r + t, s + a, u + l));
            if (f) for (let t of f) if (ie(e.vertices[t], n) <= o) {
              h = t;
              break }
          }
          if (h) l.set(t, h);
          else {
            let e = c(r, s, u), n = i.get(e);
            n || i.set(e, n = []), n.push(t)
          }
      }
      if (!l.size) return K(e), e;
      let u = e => {
        let t = l.get(e);
        for (; t && l.has(t);) t = l.get(t);
        return t || e
      };
      for (let t of Object.values(e.segments)) t.a = u(t.a), t.b = u(t.b);
      for (let t of e.sequences) t.first && (t.first = u(t.first));
      for (let [t, n] of l) {
        let r = u(n)
;e.freeHandles?.[t]&&!e.freeHandles[r]&&(e.freeHandles[r]=e.freeHandles[t]),e.freeHandles&&delete e.freeHandles[t],delete e.vertices[t]}K(e)}(n),n
  }(.5 * Math.max(0, +t.diameter || 0), r);
  else if ("cylinder" === e) n = me(.5 * Math.max(0, +t.diameter || 0), 0, t.height, r);
  else if ("capsule" === e)
    n = function(e, t, n, r) {
    e = Math.max(0, +e || 0), t = Math.max(0, +t || 0), n = Math.max(t, +n || 0);
    const s = Math.max(0, .5 * (n - t))
      ;
      if (s <= Math.max(1e-9, 1e-9 * e)) return me(e, 0, t, r);
      const o = E({ angle: r }), a = N(o, !1), i = .5 * -t, l = .5 * t, c = .5522847498307936, u =
        F(o, [0, .5 * -n, 0]), d = F(o, [0, .5 * n, 0]);
      if (t <= Math.max(1e-9, 1e-9 * e)) {
        const h = F(o, [e, 0, 0]);
        let p = O(o, a, u, h, [e * c, 0, 0], [0, -s * c, 0]);
        return o.segments[p].soft = !0,
        p = O(o, a, h, d, [0, s * c, 0], [e * c, 0, 0]),
        o.segments[p].soft = !0,
        lt(o, { angle: 360 })
      }
      const h = F(o, [e, i, 0]), f = F(o, [e, l, 0]);
      let p = O(o, a, u, h, [e * c, 0, 0], [0, -s * c, 0])
      ;
      return o.segments[p].soft = !0,
      p = O(o, a, h, f, [0, t / 3, 0], [0, -t / 3, 0]),
      o.segments[p].soft = !0,
      p = O(o, a, f, d, [0, s * c, 0], [e * c, 0, 0]),
      o.segments[p].soft = !0,
      lt(o, { angle: 360 })
  }(.5 * Math.max(0, +t.diameter || 0), t.cylinderHeight, t.totalHeight, r);
  else if ("nut" === e)
    n = function(e, t) {
    const n = e.kind || "hex", r = e.size || "M6";
    if ("rivet" === n || "rivet_csk" === n) {
        const e = "rivet" === n ? ze : qe, s = e[r] || e.M6, o = Ne(s.body / 2, 4),
          a = Ne(s.head / 2, 4), i = Ne(s.d / 2, 4, !0), l = "rivet_csk" === n,
          c = l ? s.L : s.L + s.K, u = c - s.K;
        return De([
            { y: 0, desc: o },
            { y: u, desc: o },
            { y: l ? u + (s.head - s.body) / 2 : u, desc: a },
            { y: c, desc: a }
          ], i, i, t)
      }
      if ("tslide" === n) return Le(Ie[r] || Ie["8/M6"], !1, t);
      if ("tswivel" === n) return Le(je[r] || je["8/M6"], !0, t);
      if ("insert" === n) {
        const e = Ee[r] || Ee.M6;
        if (e.body === e.flange) return Be(Ne(e.body / 2, 4), e.d, e.h, t)
        ;
        const n = Ne(.5 * e.body, 4), s = Ne(.5 * e.flange, 4), o = Ne(.5 * e.d, 4, !0),
          a = Math.min(Math.max(.6, .08 * e.h), 1.6), i = Math.max(0, e.h - a);
        return De([{ y: 0, desc: n }, { y: i, desc: n }, { y: i, desc: s }, { y: e.h, desc: s }], o, o, t)
      }
      if ("flange" === n) {
        const e = ke[r] || ke.M6, n = Pe(e.s), s = Ne(.5 * e.flange, 4), o = Ne(.5 * e.d, 4, !0), a =
          Math.min(.45 * e.h, e.c);
        return De([{ y: 0, desc: s }, { y: a, desc: s }, { y: a, desc: n }, { y: e.h, desc: n }], o, o, t)
      }
      if ("nyloc" === n) {
        const e = Se[r] || Se.M6, n = Pe(e.s), s = Ne(.47 * e.s, 4), o = Ne(.5 * e.d, 4, !0), a =
          Math.min(e.h, Math.max(0, e.m));
        return De([{ y: 0, desc: n }, { y: a, desc: n }, { y: a, desc: s }, { y: e.h, desc: s }], o, o, t)
      }
      const s = "high" === n ? Ae : we, o = s[r] || s[Object.keys(s)[0]]
      ;
      return Be(Pe(o.s), o.d, o.h, t)
    }(t, r);
    else if ("washer" === e)
      n = function(e, t) {
      const n = e.standard || "DIN125", r = Fe[n] || Fe.DIN125, s =
        r[e.size] || r.M6 || r[Object.keys(r)[0]];
      if ("DIN6797J" === n)
        return function(e, t) {
        const n = E({ angle: t
      }), r = e.teeth, s = e.od / 2, o = e.id / 2, a = o + .58 * (s - o), i = fe / r, l = .28 * i, c =
      e.e / 2, u = Ne(s, 4);
    Ce(n, Te(n, u, c - e.t / 2), Te(n, u, c + e.t / 2));
    const h = [];
    for (const t of [0, 1]) {
      const s = N(n, !0), o = [];
      for (let s = 0; s < r; s++)
        for (const r of [-1, 1]) {
        const u = s * i + r * l
;o.push(F(n,[a*Math.cos(u),c+(t-.5)*e.t,a*Math.sin(u)]))}for(let e=0;e<r;e++){O(n,s,o[2*e],o[2*e+1],[0,0,0],[0,0,0])
          ;
          const t = e * i + l, c = (e + 1) * i - l, u = 4 / 3 * Math.tan((c - t) / 4) * a,
            h = O(n, s, o[2 * e + 1], o[(2 * e + 2) % (2 * r)], [-Math.sin(t) * u, 0, Math.cos(t) * u],
            [Math.sin(c) * u, 0, -Math.cos(c) * u]
          );
          n.segments[h].soft = !0
        }
        h.push(o)
      }
      Ce(n, h[0], h[1]);
      for (let t = 0; t < r; t++) {
          const r = t * i, s = [Math.cos(r), Math.sin(r)], a = [-Math.sin(r), Math.cos(r)],
            u = Math.max(1.3 * e.e, 2 * o * Math.sin(l)),
            f = Math.asin(Math.min(.95, e.e / Math.hypot(u, e.t))) - Math.atan2(e.t, u),
            d = [];
          for (const r of [0, 1]) {
            const i = [];
            for (const t of [-1, 1]) {
          const l = t * u / 2, h = (r - .5) * e.t, d = l * Math.cos(f) - h * Math.sin(f), p =
            c + l * Math.sin(f) + h * Math.cos(f);
          i.push(F(n, [o * s[0] + d * a[0], p, o * s[1] + d * a[1]]))
        }
        d.push(i), Ve(n, i[0], i[1]);
        for (let e = 0; e < 2; e++) Ve(n, h[r][2 * t + e], i[e])
      }
      Ce(n, d[0], d[1])
    }
    return n
  }(s, t)
      ;
      if ("DIN127A" === n)
        return function(e, t) {
        const n = E({ angle: t }), r = 16 * Math.PI / 180, s = .5 * r, o = fe - .5 * r - s, a = .5 * e.id, i =
          a + e.b, l = Math.max(0, e.h - e.t), c = l / o, u = [];
        for (const t of [i, a])
          for (const r of [0, 1]) {
          const a = N(n, !1), i = [];
          for (let a = 0; a <= 4; a++) {
const c=s+o*a/4,u=l*a/4+r*e.t;i.push(F(n,[Math.cos(c)*t,u,Math.sin(c)*t]))}for(let e=0;e<4;e++){
          const r = s + o * e / 4, l = s + o * (e + 1) / 4, u = l - r, h = 4 / 3 * Math.tan(u / 4) * t,
            f = [-Math.sin(r) * h, c * u / 3, Math.cos(r) * h],
            d = [Math.sin(l) * h, -c * u / 3, -Math.cos(l) * h], p = O(n, a, i[e], i[e + 1], f, d);
          n.segments[p].soft = !0
        }
        u.push(i)
      }
      const [h, f, d, p] = u
        ;
        for (let e = 0; e <= 4; e++)
          Ve(n, h[e], f[e]), Ve(n, d[e], p[e]), Ve(n, h[e], d[e]), Ve(n, f[e], p[e]);
        return n
      }(s, t);
      const o = Ne(.5 * s.od, 4), a = Ne(.5 * s.id, 4, !0);
      return De([{ y: 0, desc: o }, { y: s.t, desc: o }], a, a, t)
    }(t, r);
    else if ("bolt" === e)
      n = function(e, t) {
      ye(e)
      ;
      const n = ge[e.standard], [r, s, o, a, i, l] = n.rows[e.size], c = e.length,
        u = E({ angle: t }), h = (e, t) => Te(u, Ne(e, 4), t), f = "countersunk" === n.head,
        d = f ? -o : 0, p = f ? 0 : o;
      let m;
      if (n.point) {
        const e = F(u, [0, -c, 0]);
        m = h(r / 2, -c + Math.min(.85 * r, .4 * (c - o)))
        ;
        for (const t of m) Ve(u, e, t)
      } else {
        const e = Math.min(.45 * l, .1 * r), t = h(r / 2 - e, -c);
        m = h(r / 2, -c + e), Ce(u, t, m)
      }
      const g = h(r / 2, d);
      if (Ce(u, m, g), "hex" === n.head) {
        const e = Te(u, Pe(a), 0), t = Te(u, Pe(a), o);
        Ce(u, e, t)
      } else if ("flange" === n.head) {
        const e = h(s / 2, 0), t = h(s / 2, i);
        Ce(u, e, t);
        const n = Te(u, Pe(a), i), r = Te(u, Pe(a), o);
        Ce(u, n, r)
      } else if (f) {
        const e = Math.max(0, o - (s - r) / (2 * Math.tan((n.angle || 90) * Math.PI / 360))), t =
          h(s / 2, -e);
        if (Ce(u, g, t), e > 1e-10) {
          const e = h(s / 2, 0);
          Ce(u, t, e) }
    } else if ("cap" === n.head) {
      const e = h(s / 2, 0), t = h(s / 2, o);
      Ce(u, e, t) } else {
      const e = s / 2,
        t = "hex" === n.drive ? Math.min(.84 * e, a / Math.sqrt(3) + .04 * r) : Math.min(.86 * e,
        .52 * a + .03 * r
      ), i = "pan" === n.head?.48 * o : .1 * o, l = h(e, 0), c = h(e, i), f = h(t, o);
      Ce(u, l, c)
        ;
        for (let n = 0; n < 4; n++) {
          const r = fe * n / 4, s = N(u, !1),
            a = O(u, s, c[n], f[n], [0, .5522847498307936 * (o - i), 0],
            [.5522847498307936 * (e - t) * Math.cos(r), 0, .5522847498307936 * (e - t) * Math.sin(r)]
          );
          u.segments[a].soft = !0
        }
      }
      if ("hex" === n.drive) {
        const e = Pe(a), t = Te(u, e, p), n = Te(u, e, p - i);
        Ce(u, t, n)
      } else if ("ph" === n.drive) {
        const e = Te(u, xe(a), p), t = Te(u, xe(a, .48), p - i);
        Ce(u, e, t)
      }
      return u
    }(t, r);
    else if ("tube" === e) {
      let e = .5 * Math.max(0, +t.d1 || 0)
      ;
      n = me(e, Math.min(e, .5 * Math.max(0, +t.d2 || 0)), t.height, r)
    }
    if (n) {
      n.approximation = { angle: r };
      for (let e of Object.values(n.segments))
        e.approximation = { angle: r }
    }
    return st(n)
  }
  function et(e,t){
    if("text"===e){const n=E({angle:pe(t)});cachedText(n,t.text);return n;}
    return requireSplineWasm().splinePrimitive(e,t,false);
  }
  function tt(e, t, n, options = {}) {
    if (Math.hypot(...t) <= 1e-9) return { data: I(e),
    sourceTopology: n };
  const r = E(e.approximation), s = I(e), o = new Map, rails = new Map;
  for (const e of Object.values(s.vertices))
    for (let n = 0; n < 3; n++) e[n] += t[n];
  vt(r, e, "bottom:"), vt(r, s, "top:")
    ;
    for (const t of Object.values(e.segments))
      for (const e of [t.a, t.b]) o.set(e, (o.get(e) || 0) + 1);
    for (const [e, t] of o) {
      const n = O(r, N(r), "bottom:" + e, "top:" + e);
      r.segments[n].boundary = 1 === t;
      rails.set(e, n)
    }
    st(r);
    const faces = Object.entries(e.segments).map(([id, edge]) =>
        ({
          loops: [
            [
              { edge: 'bottom:' + id, reversed: false },
              { edge: rails.get(edge.b), reversed: false },
              { edge: 'top:' + id, reversed: true },
              { edge: rails.get(edge.a), reversed: true }
            ]
          ]
        })), source = ConstructedSurface.sourceCaps(e);
    for (const prefix of ['bottom:', 'top:']) {
      if (options[prefix === 'bottom:' ? 'startCap' : 'endCap'] === false)
        for (const id of Object.keys(e.segments))
        r.segments[prefix + id].boundary = true;
      const map = new Map(Object.keys(e.segments).map(id => [id, [{ edge: prefix + id, reversed: false }]])),
        caps = ConstructedSurface.mappedCaps(r, e, map, source);
      if (caps) faces.push(...caps);
    }
    ConstructedSurface.finish(r, faces, 'extrude');
    return { data: r, sourceTopology: n, report: { openProfile: !0 } }
  }
  function nt(e, t) {
    const n = performance.now(), r = se(e), s = r.planarContours.filter(
      e => e.edges.length && e.plane?.planar
    );
    if (!s.length)
      throw Error("Extrude profile must contain a closed planar contour");
    const o = Math.abs(+t.offset || 0)
    ;
    if (o <= 1e-9) throw Error("Extrude offset must be non-zero");
    const a = [...new Set(s.flatMap(e => e.edges.map(e => e.id)))],
      i = function(e, t, { normal: n = null, tolerance: r = null, fitTolerance: s = null }= {}) {
      const o = function(e, t, { normal: n = null, tolerance: r = null }= {}) {
        let s = function(e, t) {
          let n = [...new Set(t || [])].filter(t => e.segments[t]).sort(), r = new Set(n),
            s = new Map,
            o = (e, t) => {
            let n = s.get(e);
            n || s.set(e, n = []), n.push(t) };
          if (!n.length) return { ok: !1,
          reason: "no-segments", chains: [] };
        for (let t of n) {
          let n = e.segments[t];
          o(n.a, t), o(n.b, t) }
        for (let e of s.values())
          if (e.sort(), e.length > 2)
          return { ok: !1, reason: "branched-selection", chains: [] };
        let a = new Set, i = [], l = t => {
          let n = [], o = [t], i = t;
          for (;;) {
          let l = (s.get(i) || []).find(e => r.has(e) && !a.has(e));
          if (!l) break;
          a.add(l);
          let c = e.segments[l], u = c.a !== i, h = u ? c.a : c.b;
          if (n.push({ id: l, reversed: u, s: c }), o.push(h), i = h, i === t)
            break
        }
        let l = n.length > 1 && i === t;
        return l && o.pop(), { closed: l, edges: n,
          vertices: o }
      },
        c = [...s].filter(([, e]) => 1 === e.length).map(([e]) => e).sort();
      for (let e of c) (s.get(e) || []).some(e => !a.has(e)) && i.push(l(e));
      for (; a.size < n.length;) {
        let t = n.find(e => !a.has(e)), r = e.segments[t], s = [r.a, r.b].sort()[0];
        i.push(l(s))
      }
          return i.some(e => !e.edges.length) || i.reduce((e, t) => e + t.edges.length, 0) !== n.length ?
            { ok: !1, reason: "disconnected-selection", chains: [] }: { ok: !0, reason: null, chains: i }
        }(e, t);
        if (!s.ok) return s;
        let o = [];
        for (let t of s.chains)
          for (let n of t.edges) {
let t=P(e,n.id);t&&o.push(...t)}let a=null;if(n&&x(m(n))>1e-9){
          let e = w(m(n)),
            t = o.reduce((e, t) => g(e, t), [0, 0, 0]).map(e => e / Math.max(1, o.length)),
            s = Math.max(1, ...o.map(e => A(e, t))),
            i = Number.isFinite(r) ? Math.max(1e-9, +r) : Math.max(1e-7, 1e-6 * s),
            l = Math.max(0, ...o.map(n => Math.abs(v(M(n, t), e)))), c = null,
            u = 0
          ;
          for (let n of o) {
            let r = M(n, t), s = M(r, b(e, v(r, e))), o = x(s);
            o > u && (u = o, c = w(s))
          }
          if (!c) {
            let t = [[1, 0, 0], [0, 1, 0], [0, 0, 1]].sort((t, n) =>
                Math.abs(v(e, t)) - Math.abs(v(e, n)))[0];
            c = w(y(t, e))
          }
          a = {
            origin: t, normal: e, u: c, v: w(y(e, c)), maxError: l, tolerance: i,
          planar: l <= i }
      } else
        a = ne(o) || function(e, t = null) {
        let n = null, r = null, s = 0;
        for (let t = 0; t < e.length; t++)
          for (let o = t + 1; o < e.length; o++) {
          let a = A(e[t], e[o]);
          a > s && (s = a, n = e[t], r = e[o])
        }
        if (!n || s < 1e-9) return null;
        let o = w(M(r, n)), a = t && w(m(t))
          ;
          if (!a || x(y(o, a)) < 1e-7) {
            let e = [[1, 0, 0], [0, 1, 0], [0, 0, 1]].sort((e, t) =>
                Math.abs(v(o, e)) - Math.abs(v(o, t)));
            a = w(y(o, e[0]))
          } else a = w(M(a, b(o, v(a, o))));
          let i = 0;
          Math.abs(a[1]) > Math.abs(a[i]) && (i = 1),
          Math.abs(a[2]) > Math.abs(a[i]) && (i = 2),
          !t && a[i] < 0 && (a = b(a, -1));
          let l = e.reduce((e, t) => g(e, t), [0, 0, 0]).map(t => t / e.length), c = w(y(a, o));
          return {
            origin: l, normal: a, u: o, v: c, maxError: 0, tolerance: Math.max(1e-7, 1e-6 * s), planar: !0,
            collinear: !0
          }
        }(o);
        if (a?.planar) {
          const e = a.normal,
            t = [[1, 0, 0], [0, 1, 0], [0, 0, 1]].sort((t, n) =>
              Math.abs(v(e, t)) - Math.abs(v(e, n)))[0], n = w(M(t, b(e, v(t, e))));
          a = { ...a, origin: b(e, v(o[0], e)), u: n, v: w(y(e, n)) }
        }
        return a ? a.planar ? { ok: !0, reason: null, chains: s.chains, plane: a }: { ok: !1,
        reason: "non-planar-selection", chains: s.chains, plane: a }:
        { ok: !1, reason: "degenerate-selection", chains: s.chains, plane: null }
    }(e, t, { normal: n, tolerance: r });
    if (!o.ok) {
      const e = Error("Outline: " + o.reason);
      throw e.reason = o.reason, e
    }
      const a = o.plane,
        i = e => [v(M(e, a.origin), a.u), v(M(e, a.origin), a.v)],
        l = o.chains.map(t => ({
            closed: t.closed,
            curves: t.edges.map(t => ({ id: t.id, cp: Y(e, t).map(i), soft: !!e.segments[t.id].soft }))
          }));
      return { analysis: o, prepared: G.prepare(l, { fitTolerance: s
}),plane:a}}(e,a,{normal:s[0].plane.normal
  }), l = G, c = i.plane,
  u = c.normal.map(e => e * ((+t.offset || 0) < 0 ? -1 : 1)),
  h = (e, t) => c.origin.map((n, r) => n + e[0] * c.u[r] + e[1] * c.v[r] + t * u[r]),
  f = Math.min(Math.max(0, +t.startSize || 0), .5 * o),
  d = Math.min(Math.max(0, +t.endSize || 0), .5 * o), p = (e, t) => {
  let n = !1
      ;
      for (let r = 0, s = t.length - 1; r < t.length; s = r++) {
        const o = t[s], a = t[r];
        o[1] > e[1] != a[1] > e[1] && e[0] < o[0] + (e[1] - o[1]) * (a[0] - o[0]) / (a[1] - o[1]) &&
          (n = !n)
      }
      return n
    },
      S = i.prepared.paths.map((e, t) => ({
          curves: e.curves.map(e => ({ ...e,
    cp: e.cp.map(i.prepared.toWorld) })), chain: i.analysis.chains[t] })),
k = S.map(e => e.curves.flatMap(e => l.flatten(e.cp, i.prepared.tol * i.prepared.scale).slice(0, -1).map(
e => e.p
)));
for (let O = 0; O < S.length; O++) {
      const T = k.reduce((e, t, n) => e + (O !== n && p(k[O][0], t) ? 1 : 0), 0);
      l.area(k[O]) > 0 != (T % 2 == 0) && (S[O].curves =
          S[O].curves.slice().reverse().map(e => ({ ...e, cp: e.cp.slice().reverse() })))
    }
    const z = new Map,
      insetTolerance = Math.max(1e-7, 8 * i.prepared.tol * i.prepared.scale),
      insetBounds = [[Infinity, Infinity], [-Infinity, -Infinity]];
    for (const loop of k)
      for (const point of loop)
      for (let axis = 0; axis < 2; axis++) {
      insetBounds[0][axis] = Math.min(insetBounds[0][axis], point[axis]);
      insetBounds[1][axis] = Math.max(insetBounds[1][axis], point[axis]);
    }
    function validateInset(result, size) {
      for (const loop of result.loops)
        for (const piece of loop.pieces)
        for (const parameter of [0, .5]) {
        const point = l.value(piece.cp, parameter);
        let inside = false, distance2 = Infinity;
        for (const polygon of k)
          for (let j = 0; j < polygon.length; j++) {
          const a = polygon[j], b = polygon[(j + 1) % polygon.length], dx = b[0] - a[0],
            dy = b[1] - a[1], length2 = dx * dx + dy * dy,
            t = length2 ? Math.max(0,
            Math.min(1, ((point[0] - a[0]) * dx + (point[1] - a[1]) * dy) / length2)
          ) : 0, x = point[0] - a[0] - t * dx, y = point[1] - a[1] - t * dy;
          distance2 = Math.min(distance2, x * x + y * y);
          if (a[1] > point[1] !== b[1] > point[1] && point[0] < a[0] + (point[1] - a[1]) * dx / dy)
            inside = !inside;
        }
        const distance = Math.sqrt(distance2);
        if (!inside && distance > insetTolerance || distance + insetTolerance < size)
          throw Error("Extrude bevel is too large: the inset cap leaves the profile's filled region");
      }
    }
    const q = e => {
      if (!z.has(e)) {
        if (e > .5 * Math.min(...insetBounds[1].map((v, k) => v - insetBounds[0][k])) + insetTolerance)
          throw Error("Extrude bevel is too large: the inset cap collapses");
        const t = l.offset(i.prepared, -e);
        validateInset(t, e);
        z.set(e, t)
      }
      return z.get(e)
    };
    function E(t) {
      if (t.loops.length !== S.length) return null;
      const n = new Map;
      for (const r of t.loops) {
        const t = new Set(r.pieces.map(e => e.source).filter(t => e.segments[t])),
          s = S.findIndex(e => [...t].every(t => e.curves.some(e => e.id === t)));
        if (s < 0 || n.has(s) || !t.size) return null;
        let o = r.pieces.slice(), a = o.findIndex(t => e.segments[t.source])
        ;
        o = o.slice(a).concat(o.slice(0, a));
        const i = [];
        for (const t of o) {
          const n = i.at(-1);
          !n || n.id !== t.source && e.segments[t.source] ?
            i.push({ id: t.source, curves: [t.cp] }) : n.curves.push(t.cp)
        }
        i.length > 1 && i[0].id === i.at(-1).id && (i[0].curves =
            i.at(-1).curves.concat(i[0].curves), i.pop());
        const l = S[s].curves.map(e => e.id), c = i.map(e => l.indexOf(e.id));
        if (c.some(e => e < 0) || new Set(c).size !== c.length)
          return null;
        let u = 0
;for(let e=0;e<c.length;e++)c[(e+1)%c.length]<=c[e]&&u++;if(1!==u)return null;n.set(s,i)}return n}const I=f?E(q(f)):null,j=d?E(q(d)):null
    ;
    if (f && !I || d && !j || !S.every((e, t) => e.curves.filter(
          e => (!f || I.get(t).some(t => t.id === e.id)) && (!d || j.get(t).some(t => t.id === e.id))
        ).length >= 2))
      throw Error("Extrude bevel is too large: the inset cap changes topology and can no longer remain one planar contour set")
    ;
    {
      const C = [];
      function F(e) {
        const t = e.map(e => {
            let t = 0, n = e[0];
            for (let r = 1; r <= 16; r++) {
              const s = l.value(e, r / 16);
              t += Math.hypot(s[0] - n[0], s[1] - n[1]), n = s
            }
            return t
          }), n = t.reduce((e, t) => e + t, 0), r = [0];
        for (const e of t) r.push(r.at(-1) + e / n)
        ;
        return r[r.length - 1] = 1, { curves: e, knots: r }
      }
      function N(e, t, n) {
        let r = 0;
        for (; r + 1 < e.curves.length && t >= e.knots[r + 1] - 1e-10;)
          r++;
        const s = e.knots[r], o = e.knots[r + 1]
        ;
        return l.slice(e.curves[r], Math.max(0, Math.min(1, (t - s) / (o - s))),
          Math.max(0, Math.min(1, (n - s) / (o - s)))
        )
      }
      for (let D = 0; D < S.length; D++) {
        const B = S[D], R = [],
          L = B.curves.map(e => ({ id: e.id, curves: [e.cp]
      })),
    H = B.curves.map(e => e.id).filter(e => (!f || I.get(D).some(t => t.id === e)) &&
      (!d || j.get(D).some(t => t.id === e)));
  if (H.length < 2)
    throw Error("Extrude: offset has too few stable correspondence anchors");
  const U = e => H.map((t, n) => {
          const r = H[(n + 1) % H.length], s = e.findIndex(e => e.id === t), o = [];
          let a = s;
          do {
            o.push(...e[a].curves), a = (a + 1) % e.length } while (e[a].id !== r && a !== s);
          return F(o)
        }),
        Z = (e, t, n) => {
        const r = R.at(-1);
        r && r.inset === e && r.z === t || R.push({ inset: e, z: t, groups: U(n),
          curves: [] })
    };
    Z(f, 0, f ? I.get(D) : L), Z(0, f, L), Z(0, o - d, L), Z(d, o, d ? j.get(D) : L);
    const $ = [];
    for (let Q = 0; Q < H.length; Q++) {
      const K = [...R.flatMap(e => e.groups[Q].knots)].sort((e, t) => e - t).filter(
        (e, t, n) => !t || e - n[t - 1] > 1e-9
      );
      for (let X = 0; X + 1 < K.length; X++) {
          $.push({ id: H[Q], reversed: !1 });
          for (const _ of R)
            _.curves.push(N(_.groups[Q], K[X], K[X + 1]).map(e => h(e, _.z)))
        }
      }
      C.push({ cycle: { id: D, edges: $ }, normal: u, levels: R })
    }
    const V = ue.compose(e, C, r, t);
    return V.report = {
      ...V.report,
      backend: "extrude-outline-r48-analytic-cubic", offsetBackend: "offset-analytic-cubic-r48",
      variableCurveCounts: !0, topologyTransitions: !1,
      offsetReports: [...z.values()].map(e => e.stats), cageMilliseconds: performance.now() - n },
    V
  }
}
  function rt(e, t, n, r) {
    const s = t[0] - e[0], o = t[1] - e[1], a = t[2] - e[2], i = s * s + o * o + a * a;
    if (!(i > 0 && Number.isFinite(i))) return !1;
    const l = (n[0] * s + n[1] * o + n[2] * a) / i, c = 1 + (r[0] * s + r[1] * o + r[2] * a) / i;
    if (l < -1e-12 || c > 1 + 1e-12 || l > c + 1e-12) return !1
    ;
    const u = 128 * Number.EPSILON, h = u * u * i,
      f = e => {
      const t = o * e[2] - a * e[1], n = a * e[0] - s * e[2], r = s * e[1] - o * e[0];
      return t * t + n * n + r * r <= h * Math.max(i, e[0] * e[0] + e[1] * e[1] + e[2] * e[2])
    };
    return f(n) && f(r)
  }
  function st(e) {
    if (!e) return e
    ;
    for (const t of Object.values(e.segments))
      rt(e.vertices[t.a], e.vertices[t.b], t.ha || [0, 0, 0], t.hb || [0, 0, 0]) &&
      (t.ha = [0, 0, 0], t.hb = [0, 0, 0], t.soft = !1);
    return e
  }
  function ot(e, t, n, r) {
    let s = e?.segments?.[t]?.approximation?.angle ?? e?.approximation?.angle;
    return Number.isFinite(+s) && (n.segments[r].approximation = { angle: l(Math.round(+s), 1, 180) }), r
  }
  function at(e, t) {
    let n = Math.cos(t), r = Math.sin(t)
    ;
    return [n * e[0] + r * e[2], e[1], -r * e[0] + n * e[2]]
  }
  function it(e, t) {
    return at(e, t) }
  function lt(e, t, n = null) {
    const r = n ? c(n) : null;
    e = I(e);
    let s = 1;
    for (const t of Object.values(e.vertices))
      for (const e of t) s = Math.max(s, Math.abs(e))
    ;
    if (r) for (const e of [12, 13, 14]) s = Math.max(s, Math.abs(r.elements[e]));
    r && u(e, r.clone().invert());
    const o = Number(t.angle), a = Math.max(0, Math.min(360, Number.isFinite(o) ? o : 0));
    if (a <= 1e-7) throw Error("Lathe angle must be greater than zero")
    ;
    const i = a * de, l = 360 === a, h = Math.max(1, Math.ceil(a / 90 - 1e-10)),
      f = l ? h : h + 1,
      d = Object.keys(e.segments).flatMap(t => P(e, t));
    if (!d.length) throw Error("Lathe needs a non-empty spline profile");
    let p = s
    ;
    for (const e of d) for (const t of e) p = Math.max(p, Math.abs(t));
    const m = 64 * Number.EPSILON * p, g = e => Math.hypot(e[0], e[2]) <= m, M = e => e.every(g);
    if (!l)
      for (const t of Object.keys(e.segments)) {
      const n = P(e, t);
      if (g(n[0]) && g(n[3]) && !M(n)) {
        let r = .5, s = -1
        ;
        for (const e of [.25, .5, .75]) {
          const t = T(n, e), o = Math.hypot(t[0], t[2]);
          o > s && (s = o, r = e)
        }
        Q(e, t, r)
      }
    }
    const b = Math.max(1, Math.round(+e.approximation?.angle || 10)), degree = new Map;
    for (const edge of Object.values(e.segments))
      for (const v of [edge.a, edge.b]) degree.set(v, (degree.get(v) || 0) + 1);
    const v = new Set([...degree].filter(([, count]) => count === 1).map(([id]) => id));
    const y = E({ angle: b }), x = new Map, w = new Set, S = new Set, profileCopies = new Map,
      axisCopies = new Map, angularCopies = new Map,
      A = (t, n) => {
      const r = e.vertices[n], s = g(r), o = (s ? "axis" : t) + ":" + n;
      return x.has(o) || x.set(o, F(y, s ? [0, r[1], 0] : at(r, i * t / h))),
      x.get(o)
    };
    for (let t = 0; t < f; t++)
      for (const n of e.sequences) {
      const r = gt(e, n);
      let s = null, o = null;
      const a = r.edges.every(t => !M(P(e, t.id)));
      for (const c of r.edges) {
        const r = e.segments[c.id], u = P(e, c.id), f = M(u);
        if (f && (l || w.has(c.id))) {
          s = null, o = null
          ;
          continue
        }
        f && w.add(c.id);
        const d = A(t, c.from), p = A(t, c.to), m = i * t / h;
        if (d === p) continue;
        s && o === d || (s = N(y, !!n.closed && a));
        const g = it(c.reversed ? r.hb : r.ha, m), b = it(c.reversed ? r.ha : r.hb, m), v =
          O(y, s, d, p, g, b);
        y.segments[v].soft = !!r.soft,
        ot(e, c.id, y, v),
        profileCopies.set(t + ':' + c.id, { edge: v, reversed: c.reversed }),
        f && axisCopies.set(c.id, { edge: v, reversed: c.reversed }),
o=p,S.add(c.from),S.add(c.to)}}for(const t of S){const n=e.vertices[t];if(g(n))continue;const r=N(y,l);for(let e=0;e<h;e++){
        const n = l ? (e + 1) % f : e + 1, s = i * e / h, o = i * (e + 1) / h,
          a = 4 / 3 * Math.tan((o - s) / 4), c = A(e, t), u = A(n, t), d = y.vertices[c],
          p = y.vertices[u],
          m = O(y, r, c, u, [d[2] * a, 0, -d[0] * a], [-p[2] * a, 0, p[0] * a]);
        angularCopies.set(t + ':' + e, m),
        y.segments[m].soft = !0,
        v.has(t) && (y.segments[m].boundary = !0),
        y.segments[m].approximation = { angle: b }
      }
    }
    y.sequences = y.sequences.filter(e => e.segments.length);
    const k = ae(y);
    if (!k.ok) throw Error(k.errors.join("; "));
    r && u(y, r);
    st(y);
    if (d.every(point => Math.abs(point[1] - d[0][1]) <= m))
      return y;
    const faces = [],
      ring = (station, id) => profileCopies.get(station + ':' + id) || axisCopies.get(id),
      rail = (id, station, reversed = false) => {
      const edge = angularCopies.get(id + ':' + station);
      return edge ? { edge, reversed }: null;
    };
    for (const [id, edge] of Object.entries(e.segments)) {
      if (M(P(e, id))) continue;
      for (let station = 0; station < h; station++) {
        const next = l ? (station + 1) % f : station + 1, a = ring(station, id), b = ring(next, id);
        if (a && b)
          faces.push({
            grid:'lathe',loops: [
              [
                a,
                rail(edge.b, station),
                { edge: b.edge, reversed: !b.reversed },
                rail(edge.a, station, true)
              ].filter(Boolean)
            ]
          });
      }
    }
    if (!l) {
      const source = ConstructedSurface.sourceCaps(e);
      if (!source) return y;
      for (const station of [0, f - 1]) {
        const map = new Map(Object.keys(e.segments).map(id =>
              [id, ring(station, id) ? [ring(station, id)] : null])),
          caps = ConstructedSurface.mappedCaps(y, e, map, source);
        if (!caps) return y;
        faces.push(...caps);
      }
    }
    if (v.size) {
      const extra = ConstructedSurface.boundaryCaps(y, faces);
      if (!extra) return y;
      faces.push(...extra);
    }
    ConstructedSurface.finish(y, faces, 'lathe');
    return y
  }
  function ct(e, t = !1) {
    return t ? {
    vertices: [e.vertices[0], ...e.vertices.slice(1).reverse()],
    edges: e.edges.slice().reverse().map(e => ({ ...e, from: e.to, to: e.from, reversed: !e.reversed })) }:
    {
    vertices: e.vertices.slice().reverse(), edges: e.edges.slice().reverse().map(e => ({ ...e,
from:e.to,to:e.from,reversed:!e.reversed}))}}function ut(e){let t=0;for(let n=1;n<e.length;n++)t+=ie(e[n-1],e[n]);return t}function ht(e,t){
    let n = (new a).fromArray(e[0]), r = (new a).fromArray(e[1]), s = (new a).fromArray(e[2]),
      o = (new a).fromArray(e[3]), i = 1 - t;
    return n.multiplyScalar(i * i * i).addScaledVector(r, 3 * i * i * t).addScaledVector(s, 3 * i * t * t).addScaledVector(
      o,
      t * t * t
    )
  }
  function ft(e, t, r, s, o, l, c) {
    if (c <= 0) return { p: ht(r, 0), t: e.t.clone(), n: e.n.clone(), b: e.b.clone() };
    if (c >= 1) return { p: ht(r, 1), t: t.t.clone(), n: t.n.clone(), b: t.b.clone() }
    ;
    const u = e => (new a).fromArray(n.SurfacePatch.tangentVector(r, e)).normalize().multiplyScalar(o);
    let h = u(c);
    h.lengthSq() < 1e-20 && (h = e.t.clone().lerp(t.t, c).normalize())
    ;
    const f = (new i).setFromUnitVectors(u(0), e.t), d = (new i).setFromUnitVectors(u(1), t.t);
    h.applyQuaternion(f.slerp(d, c)).normalize();
    const p = e => {
      const t = e.n.clone().applyQuaternion((new i).setFromUnitVectors(e.t, h))
      ;
      return t.addScaledVector(h, -t.dot(h)).normalize()
    }, m = p(e), g = p(t),
      M = Math.atan2(h.dot((new a).crossVectors(m, g)), m.dot(g)), b = m.applyAxisAngle(h, M * c),
      v = (new a).crossVectors(h, b).normalize();
    return { p: ht(r, c), t: h, n: b, b: v }
  }
  const dt = new WeakMap
  ;
  function pt(e, t, r, s, o, i = !1) {
    let l = dt.get(e);
    if (!l || l.start !== t || l.finish !== r || l.sign !== s || i && !l.residuals) {
      const o = ["n", "b", "t"], c = o.map(() => [new a, new a]), u = [];
      for (const [n, a] of X.gauss) {
        const l = 1 - n, h = 3 * l * l * n, f = 3 * l * n * n, d = n * n * (3 - 2 * n), p =
          ft(t, r, e, 0, s, 0, n);
        i && u.push({ t: n, frame: p });
        for (let e = 0; e < 3; e++) {
          const n = o[e], s = p[n].clone().addScaledVector(t[n], d - 1).addScaledVector(r[n], -d);
          c[e][0].addScaledVector(s, a * h),
          c[e][1].addScaledVector(s, a * f)
        }
      }
      l = {
        start: t,
        finish: r,
        sign: s,
        handles: o.map((e, n) => [
            t[e].clone().addScaledVector(c[n][0], 80 / 3).addScaledVector(c[n][1], -20),
            r[e].clone().addScaledVector(c[n][0], -20).addScaledVector(c[n][1], 80 / 3)
          ])
      }
      ;
      const h = (t, r) => t.t.dot((new a).fromArray(n.SurfacePatch.tangentVector(e, r)).normalize().multiplyScalar(
          s
        )) > 1 - 1e-10;
      // The derivative of either transverse axis of a rotation-minimizing
      // frame is parallel to the tangent, also on a spatial curve. Fit
      // just the two signed speeds instead of rotating the end handles.
      if (h(t, 0) && h(r, 1)) {
        const e = 3 / 35, n = 9 * t.t.dot(r.t) / 140, s = e * e - n * n;
        for (let a = 0; a < 2; a++) {
          const i = t.t.dot(c[a][0]), u = r.t.dot(c[a][1]);
          l.handles[a][0].copy(t[o[a]]).addScaledVector(t.t, (e * i - n * u) / s),
          l.handles[a][1].copy(r[o[a]]).addScaledVector(r.t, (e * u - n * i) / s)
        }
      }
      i && (l.residuals = u.map(({ t: e, frame: n }) => {
            const s = 1 - e, a = new Float64Array(9);
            for (let i = 0; i < 3; i++) {
              const c = o[i]
          ;
          n[c].clone().addScaledVector(t[c], -s * s * s).addScaledVector(l.handles[i][0], -3 * s * s * e).addScaledVector(
            l.handles[i][1],
            -3 * s * e * e
          ).addScaledVector(r[c], -e * e * e).toArray(a, 3 * i)
        }
        return a
      })),
  dt.set(e, l)
}
return l
}
  function gt(e, t) {
    let n = t.segments.map(t => e.segments[t]).filter(Boolean);
    if (!n.length) return { vertices: [], edges: [] };
    let r = n[0], s = n[1], o = r.a, a = r.b;
    s && s.a !== a && s.b !== a && (s.a === o || s.b === o) && (o = r.b, a = r.a);
    let i = [o, a], l = [{ id: r.id, from: o, to: a, reversed: r.a !== o }], c = a
    ;
    for (let e = 1; e < n.length; e++) {
      let t = n[e], r = c, s = t.a === c ? t.b : t.b === c ? t.a : null;
      if (!s)
        throw new Error("Sweep path segments must form one ordered chain");
      l.push({ id: t.id, from: r, to: s, reversed: t.a !== r }), i.push(s), c = s
    }
    return t.closed && i.at(-1) === i[0] && i.pop(), { vertices: i, edges: l }
  }
  function Mt(e) {
    const t = new Map, n = new Set, r = [];
    for (const [n, r] of Object.entries(e.segments))
      for (const e of [r.a, r.b]) t.has(e) || t.set(e, []), t.get(e).push(n);
    const s = (s, o) => {
      const a = [o], i = [];
      let l = o;
      for (; s && !n.has(s);) {
        const r = e.segments[s], c = r.a === l ? r.b : r.a;
        if (n.add(s),
          i.push({ id: s, from: l, to: c, reversed: r.a !== l }),
          a.push(c),
          l = c,
          l === o || 2 !== t.get(l).length)
          break;
        s = t.get(l).find(e => !n.has(e))
      }
      const c = a.at(-1) === o
;c&&a.pop(),r.push({id:"chain:"+r.length,closed:c,vertices:a,edges:i})};for(const[e,r]of t)if(2!==r.length)for(const t of r)n.has(t)||s(t,e)
    ;
    for (const t of e.sequences || [])
      for (const r of t.segments)
      e.segments[r] && !n.has(r) && s(r, e.segments[r].a);
    for (const [t, r] of Object.entries(e.segments))
      n.has(t) || s(t, r.a);
    return r
  }
  function vt(e, t, n) {
    const r = e => null == e ? e : n + e;
    for (const [n, s] of Object.entries(t.vertices))
      e.vertices[r(n)] = s
    ;
    for (const [n, s] of Object.entries(t.segments))
      e.segments[r(n)] = { ...s, id: r(n), a: r(s.a), b: r(s.b), sequence: r(s.sequence) };
    for (const n of t.sequences)
      e.sequences.push({ ...n, id: r(n.id), first: r(n.first), segments: n.segments.map(r) })
  }
  // Treat each spline as one coordinate of a tensor product. Traversal is
  // local to a chain, never a property of the authored spline.
  // A symmetric section may have several equally close anchors. A few ulps
  // of trig or unit-conversion noise must not rotate the whole section.
  const sweepCompare=(a,b)=>Math.abs(a-b)<=16*Number.EPSILON*Math.max(Math.abs(a),Math.abs(b))?0:a-b;
  const comparePoint=(p,q)=>sweepCompare(p[0],q[0])||sweepCompare(p[1],q[1])||sweepCompare(p[2],q[2]);
  function sweepAxis(source){
    const data=I(source);
    for(const chain of Mt(data))if(chain.closed&&chain.edges.length===2)
      for(const edge of chain.edges)Q(data,edge.id,.5);
    const chains=Mt(data),controls=[],vertices=new Map(),ends=new Set();
    for(const chain of chains){
      for(const id of chain.vertices)vertices.set(id,data.vertices[id]);
      for(const edge of chain.edges)controls.push(...P(data,edge.id));
      if(!chain.closed){ends.add(chain.vertices[0]);ends.add(chain.vertices.at(-1));}
    }
    if(!chains.length)throw Error('Sweep needs two splines with segments');
    const lo=controls[0].slice(),hi=lo.slice();
    for(const p of controls)for(let k=0;k<3;k++){
      lo[k]=Math.min(lo[k],p[k]);hi[k]=Math.max(hi[k],p[k]);
    }
    const center=S(lo,hi,.5),plane=ne(controls);
    return {data,chains,controls,vertices,ends,center,normal:plane?.planar?plane.normal:null,
      frames:new Map(),spans:new Map(),copies:new Map()};
  }
  function sweepJoint(left,right){
    // Include the interior of a section: a rail often meets the centre of
    // a ring without touching a single control point. Break equal distances
    // by physical location, so swapping inputs or relabelling vertices is inert.
    const contacts=axis=>[...axis.vertices.values(),axis.center];
    let distance=Infinity,joint;
    const L=contacts(left),R=contacts(right);
    for(const p of L)for(const q of R){
      const d=A(p,q),order=joint?sweepCompare(d,distance):-1;
      if(order>0)continue;
      const mid=b(g(p,q),.5);
      if(order<0||comparePoint(mid,joint)<0){joint=mid;distance=d;}
    }
    return joint;
  }
  function sweepChain(axis,chain,joint){
    const {data,vertices}=axis;
    const compare=(s,t)=>sweepCompare(A(vertices.get(s),joint),A(vertices.get(t),joint))||
      comparePoint(vertices.get(s),vertices.get(t));
    let order=chain;
    if(chain.closed){
      const start=chain.vertices.reduce((a,b)=>compare(a,b)<=0?a:b),at=chain.vertices.indexOf(start);
      const rotate=list=>list.slice(at).concat(list.slice(0,at));
      order={vertices:rotate(chain.vertices),edges:rotate(chain.edges)};
      if(compare(order.vertices[1],order.vertices.at(-1))>0)order=ct(order,true);
    }else if(compare(chain.vertices[0],chain.vertices.at(-1))>0)order=ct(chain);
    const {edges,vertices:ids}=order;
    const curves=edges.map(e=>e.reversed?P(data,e.id).reverse():P(data,e.id));
    const tangent=(cp,t)=>new a().fromArray(n.SurfacePatch.tangentVector(cp,t)).normalize();
    const dirs=curves.map(cp=>[tangent(cp,0),tangent(cp,1)]);
    const total=curves.reduce((sum,cp)=>sum+ut(cp),0)||1;
    let dist=0;
    const frames=ids.map((id,j)=>{
      const incoming=j?dirs[j-1][1]:chain.closed?dirs.at(-1)[1]:null;
      const outgoing=dirs[j]?.[0]||(chain.closed?dirs[0][0]:null);
      const t=(incoming||outgoing).clone().add(outgoing||incoming);
      if(t.lengthSq()<1e-18)t.copy(outgoing||incoming);
      t.normalize();
      const f={p:new a().fromArray(vertices.get(id)),t,station:dist/total};
      if(incoming&&outgoing&&incoming.dot(outgoing)<1-1e-10){
        // Intersect the adjacent offset lines in the bend plane. A plain
        // bisector rotation shrinks both offsets at a sharp corner.
        f.bend=outgoing.clone().sub(incoming).normalize();
        f.stretch=Math.min(4,1/Math.max(1e-8,t.dot(incoming)));
      }
      if(curves[j])dist+=ut(curves[j]);
      return f;
    });
    const first=frames[0];
    let normal=new a().fromArray(axis.normal||[0,0,1]);
    if(Math.abs(normal.dot(first.t))>.9999)normal.set(1,0,0);
    normal.addScaledVector(first.t,-normal.dot(first.t)).normalize();
    for(let j=0;j<frames.length;j++){
      const f=frames[j];
      if(j)normal.applyQuaternion(new i().setFromUnitVectors(frames[j-1].t,f.t));
      f.n=normal.addScaledVector(f.t,-normal.dot(f.t)).normalize().clone();
      f.b=new a().crossVectors(f.t,f.n).normalize();
    }
    if(chain.closed){
      const last=frames.at(-1),end=last.n.clone().applyQuaternion(new i().setFromUnitVectors(last.t,first.t));
      const twist=Math.atan2(first.t.dot(new a().crossVectors(end,first.n)),end.dot(first.n));
      for(const f of frames){
        f.n.applyAxisAngle(f.t,twist*f.station);
        f.b.crossVectors(f.t,f.n).normalize();
      }
    }
    const anchor=ids.reduce((s,t)=>compare(s,t)<=0?s:t);
    return {frames,curves,edges,ids,first:frames[ids.indexOf(anchor)]};
  }
  function sweepFields(axis,other,joint,tangent){
    // Each coordinate supplies a linear displacement field to the other.
    // Bound the field by its change over each span: a turn whose offset
    // crosses its centre of curvature cannot define a regular outline.
    const basis=[[1,0,0],[0,1,0],[0,0,1]];
    const strips=axis.chains.map(chain=>sweepChain(axis,chain,joint));
    const displaced=other.controls.map(p=>M(p,joint));
    let reach=0;
    for(let si=0;si<strips.length;si++){
      const strip=strips[si],closed=!!axis.chains[si].closed;
      const {frames,first}=strip;
      const makeColumns=(f,cols)=>basis.map(p=>{
        const out=cols[0].clone().multiplyScalar(v(p,first.n.toArray()))
          .addScaledVector(cols[1],v(p,first.b.toArray())).addScaledVector(cols[2],v(p,first.t.toArray()));
        if(f?.bend)out.addScaledVector(f.bend,(f.stretch-1)*out.dot(f.bend));
        return out.toArray();
      });
      for(const f of frames)f.columns=makeColumns(f,[f.n,f.b,f.t]);
      strip.makeColumns=makeColumns;
      if(!tangent)continue;
      for(let j=0;j<strip.edges.length;j++){
        const f=frames[j],h=frames[(j+1)%frames.length],dir=h.p.clone().sub(f.p),len=dir.length();
        if(len<=1e-10)continue;
        const d0=M(h.columns[0],f.columns[0]),d1=M(h.columns[1],f.columns[1]),d2=M(h.columns[2],f.columns[2]);
        const dirA=dir.toArray(),turnRate=closed?x(M(h.t.toArray(),f.t.toArray()))/len:0;
        for(const p of displaced){
          const deltaRot=[d0[0]*p[0]+d1[0]*p[1]+d2[0]*p[2],d0[1]*p[0]+d1[1]*p[1]+d2[1]*p[2],d0[2]*p[0]+d1[2]*p[1]+d2[2]*p[2]];
          if(closed){
            reach=Math.max(reach,Math.max(x(deltaRot)/len,turnRate*x(p)));
          }else{
            const along=v(deltaRot,dirA)/(len*len);
            const perp=x([deltaRot[0]-dirA[0]*along,deltaRot[1]-dirA[1]*along,deltaRot[2]-dirA[2]*along])/len;
            reach=Math.max(reach,Math.max(-along,perp));
          }
        }
      }
    }
    // Leave at least a quarter of the forward span for its two end
    // tangents. Fade turns continuously before an offset folds back.
    const strength=tangent?Math.max(0,Math.min(1,.75/Math.max(.75,reach),2-reach)):0;
    return {strips,strength};
  }
  function sweepOffsets(axis,other,joint){
    const {strips,strength}=axis.field,split=[];
    const offsets=other.controls.map(p=>M(p,joint));
    let extent=0;
    for(const p of offsets)extent=Math.max(extent,x(p));
    for(const strip of strips){
      const {first,frames,curves,edges,ids,makeColumns}=strip;
      const align=new i();
      if(strength&&other.normal){
        const n=new a().fromArray(other.normal),target=first.t.clone();
        if(n.dot(target)<0)target.multiplyScalar(-1);
        align.slerp(new i().setFromUnitVectors(n,target),1-other.field.strength);
      }
      // Store only the displacement from a pure translation. The same
      // formula is used for knots and both Bezier control columns.
      const field=cols=>[[1,0,0],[0,1,0],[0,0,1]].map(p=>{
        const q=new a().fromArray(p).applyQuaternion(align).toArray();
        const rotated=g(g(b(cols[0],q[0]),b(cols[1],q[1])),b(cols[2],q[2]));
        return M(S(q,rotated,strength),p);
      });
      for(let j=0;j<ids.length;j++)axis.frames.set(ids[j],field(frames[j].columns));
      for(let j=0;j<edges.length;j++){
        const e=edges[j],cp=curves[j],start=frames[j],end=frames[(j+1)%frames.length];
        const chord=M(cp[3],cp[0]);
        const line=cp.slice(1,3).every(p=>x(y(M(p,cp[0]),chord))<=1e-11*v(chord,chord));
        let handles;
        if(!strength||line){
          handles=[axis.frames.get(e.from),axis.frames.get(e.to)];
        }else{
          const turn=requireSplineWasm().splineTurnIntegral(cp,0,1,1e-5);
          const refine=turn>Math.PI/2+1e-5;
          const fit=pt(cp,start,end,1,0,refine);
          if(refine){
            // Subdivide the whole strip, never individual rails, so
            // subsequent stations still share a single transverse curve.
            const samples=offsets.map(p=>{
              const q=new a().fromArray(p).applyQuaternion(align);
              return [q.dot(first.n),q.dot(first.b),q.dot(first.t)];
            });
            if(fit.residuals.some(m=>samples.some(([u,v,w])=>
              Math.hypot(m[0]*u+m[3]*v+m[6]*w,m[1]*u+m[4]*v+m[7]*w,m[2]*u+m[5]*v+m[8]*w)*strength>
              .005*extent+1e-12)))split.push(e.id);
          }
          handles=[0,1].map(k=>field(makeColumns(null,fit.handles.map(pair=>pair[k]))));
        }
        axis.spans.set(e.id,{line,handles:e.reversed?handles.reverse():handles});
      }
    }
    return split;
  }
  function sweepApply(cols,p){
    return g(g(b(cols[0],p[0]),b(cols[1],p[1])),b(cols[2],p[2]));
  }
  function xt(left,right,_unused=null,movement='tangent'){
    let U=sweepAxis(left),V=sweepAxis(right);
    const joint=sweepJoint(U,V);
    for(let pass=0;pass<=8;pass++){
      for(const [a,b] of [[U,V],[V,U]])a.field=sweepFields(a,b,joint,movement==='tangent');
      const u=sweepOffsets(U,V,joint),v=sweepOffsets(V,U,joint);
      if(!u.length&&!v.length||pass===8)break;
      const refine=(axis,ids)=>{
        if(!ids.length)return axis;
        for(const id of ids)Q(axis.data,id,.5);
        return sweepAxis(axis.data);
      };
      U=refine(U,u);V=refine(V,v);
    }
    const data=E({angle:Math.min(left.approximation?.angle||10,right.approximation?.angle||10)});
    const pairs=new Map(),faces=[];
    // S(u,v) = J + u + v + Du(v) + Dv(u), with u and v relative to J.
    // Swapping the coordinates just transposes this same lattice.
    for(const [s,p] of U.vertices){
      const col=new Map();pairs.set(s,col);
      for(const [t,q] of V.vertices){
        const offset=g(sweepApply(U.frames.get(s),M(q,joint)),sweepApply(V.frames.get(t),M(p,joint)));
        col.set(t,F(data,g(M(g(p,q),joint),offset)));
      }
    }
    function emit(axis,other,vertex){
      const {data:src}=axis;
      for(const id of other.vertices.keys())axis.copies.set(id,new Map());
      for(const chain of axis.chains){
        const rows=[...other.vertices].map(([id,p])=>({id,p,q:N(data,chain.closed)}));
        for(const span of chain.edges){
          const e=src.segments[span.id],{line,handles}=axis.spans.get(e.id);
          const samples=[],factors=[1,1],scale=[1,1],fallback=[false,false];
          for(const {id,p,q} of rows){
            const s=vertex(e.a,id),t=vertex(e.b,id),a=data.vertices[s],b=data.vertices[t];
            const ab=M(b,a),length2=v(ab,ab);
            const refs=[e.ha,e.hb].map(h=>g(h,sweepApply(other.frames.get(id),h)));
            const h=refs.map((ref,k)=>{
              if(line)return [0,0,0];
              const base=axis.frames.get(k?e.b:e.a);
              const delta=handles[k].map((col,j)=>M(col,base[j]));
              const fitted=g(ref,sweepApply(delta,M(p,joint)));
              const forward=(k?-1:1)*v(ref,ab);
              if(length2>1e-18){
                if(forward<=0&&(k?-1:1)*v(fitted,ab)<0)fallback[k]=true;
                scale[k]=Math.min(scale[k],.45*Math.sqrt(length2/Math.max(1e-30,v(ref,ref))));
              }
              return fitted;
            });
            samples.push({s,t,h,ab,id,q,refs});
          }
          // Bound each signed speed across the whole strip. Blending toward
          // the transverse copy of the original derivative preserves G1 at
          // smooth knots. Only an already reversed tangent needs a chord.
          for(const sample of samples){
            const {h,ab,refs}=sample,length2=v(ab,ab);
            if(line||!axis.field.strength||length2<1e-18)continue;
            for(let k=0;k<2;k++){
              const sign=k?-1:1,ref=refs[k]=fallback[k]?b(ab,sign/3):b(refs[k],scale[k]);
              const target=sign*v(ref,ab),speed=sign*v(h[k],ab);
              if(target<=0)continue;
              const min=.25*target,max=.45*length2;
              if(speed<min||speed>max)factors[k]=Math.min(factors[k],
                ((speed<min?min:max)-target)/(speed-target));
              // Keep both control polygons monotone on the chord. Projection
              // alone misses a long transverse handle on a compressed bend.
              const distance=x(h[k]),limit=.48*Math.sqrt(length2);
              if(distance>limit){
                const base=x(ref);
                factors[k]=Math.min(factors[k],(limit-base)/(distance-base));
              }
            }
          }
          for(const {s,t,h,refs,id,q} of samples){
            for(let k=0;k<2;k++)if(factors[k]<1)h[k]=S(refs[k],h[k],factors[k]);
            const r=span.reversed,key=r?O(data,q,t,s,h[1],h[0]):O(data,q,s,t,h[0],h[1]);
            const copy=data.segments[key];
            copy.soft=!!e.soft;
            copy.boundary=!!e.boundary||!chain.closed&&other.ends.has(id);
            ot(src,e.id,data,key);
            axis.copies.get(id).set(e.id,{edge:key,reversed:r});
          }
        }
      }
    }
    emit(U,V,(s,t)=>pairs.get(s).get(t));
    const sweepRows=data.sequences.length;
    emit(V,U,(t,s)=>pairs.get(s).get(t));
    const opposite=ref=>({edge:ref.edge,reversed:!ref.reversed});
    for(const u of Object.values(U.data.segments))for(const v of Object.values(V.data.segments)){
      faces.push({grid:'sweep',loops:[[U.copies.get(v.a).get(u.id),V.copies.get(u.b).get(v.id),
        opposite(U.copies.get(v.b).get(u.id)),opposite(V.copies.get(u.a).get(v.id))]]});
    }
    function caps(axis,other){
      if(!other.ends.size||!axis.chains.some(q=>q.closed))return true;
      const source=ConstructedSurface.sourceCaps(axis.data);
      if(!source)return false;
      for(const id of other.ends){
        const map=new Map([...axis.copies.get(id)].map(([k,r])=>[k,[r]]));
        const list=ConstructedSurface.mappedCaps(data,axis.data,map,source);
        if(!list)return false;
        faces.push(...list);
      }
      return true;
    }
    const valid=ae(data);
    if(!valid.ok)throw Error(valid.errors.join('; '));
    st(data);
    if(caps(U,V)&&caps(V,U)&&ConstructedSurface.finish(data,faces,'sweep'))
      generatedCellPlans.get(data).sweepRows=sweepRows;
    return data;
  }
  const St = new Map;
  function At(e, t, n, r, s) {
    const o = 1 - s;
    return o * o * o * e + 3 * o * o * s * t + 3 * o * s * s * n + s * s * s * r
  }
  function kt(e) {
    const t = E(e[0]?.approximation)
    ;
    return e.forEach((e, n) => vt(t, e, "c" + n + ":")), t
  }
  function profileNormal(data) {
    const points = Object.values(data.vertices), plane = ne(points);
    if (plane?.planar) return plane.normal;
    const center = [0, 0, 0], cov = new Float64Array(9), basis = [1, 0, 0, 0, 1, 0, 0, 0, 1];
    if (!points.length) return [0, 0, 1];
    for (const p of points) for (let k = 0; k < 3; k++) center[k] += p[k] / points.length;
    for (const p of points) {
      const d = p.map((v, k) => v - center[k]);
      for (let i = 0; i < 3; i++) for (let j = 0; j < 3; j++) cov[i * 3 + j] += d[i] * d[j];
    }
    for (let pass = 0; pass < 16; pass++) {
      let changed = false;
      for (const [a, b] of [[0, 1], [0, 2], [1, 2]]) {
        const ab = cov[a * 3 + b];
        if (Math.abs(ab) <= 1e-15 * Math.max(1, Math.abs(cov[a * 3 + a]) + Math.abs(cov[b * 3 + b])))
          continue;
        changed = true;
        const tau = (cov[b * 3 + b] - cov[a * 3 + a]) / (2 * ab),
          t = (tau < 0 ? -1 : 1) / (Math.abs(tau) + Math.hypot(1, tau)), c = 1 / Math.hypot(1, t),
          sn = t * c;
        cov[a * 3 + a] -= t * ab;
        cov[b * 3 + b] += t * ab;
        cov[a * 3 + b] = cov[b * 3 + a] = 0;
        for (let k = 0; k < 3; k++) {
          if (k !== a && k !== b) {
            const x = cov[k * 3 + a], y = cov[k * 3 + b];
            cov[k * 3 + a] = cov[a * 3 + k] = c * x - sn * y;
            cov[k * 3 + b] = cov[b * 3 + k] = sn * x + c * y;
          }
          const x = basis[k * 3 + a], y = basis[k * 3 + b];
          basis[k * 3 + a] = c * x - sn * y;
          basis[k * 3 + b] = sn * x + c * y;
        }
      }
      if (!changed) break;
    }
    const axes = [0, 1, 2].map(i => [basis[i], basis[3 + i], basis[6 + i]]);
    let normal = axes[0], thickness = Infinity;
    for (const axis of axes) {
      let lo = Infinity, hi = -Infinity;
      for (const p of points) {
        const q = v(M(p, center), axis);
        lo = Math.min(lo, q);
        hi = Math.max(hi, q);
      }
      if (hi - lo < thickness) {
        thickness = hi - lo;
        normal = axis;
      }
    }
    let k = 0;
    for (let i = 1; i < 3; i++) if (Math.abs(normal[i]) > Math.abs(normal[k]))
      k = i;
    return normal[k] < 0 ? b(normal, -1) : normal;
  }

function decodeTextFont(font){
 if (font?.version !== 2 || !(font.numbers instanceof Float64Array) ||
     !(font.contours instanceof Uint8Array) || !(font.characters instanceof Uint8Array) ||
     font.numbers.length > 1000000 || !font.numbers.every(Number.isFinite) ||
     !Number.isInteger(font.characterCount) || font.characterCount < 1 ||
     font.characterCount > 4096 || !Number.isInteger(font.contourCount) ||
     font.contourCount < 1 || font.contourCount > 16384 || !Number.isFinite(font.lineHeight) ||
     !Number.isFinite(font.baseline))
   throw Error('Invalid native spline font');
 function stream(bytes) {
   let at = 0;
   return {
     uint() {
       let value = 0, multiplier = 1;
       for (let k = 0; k < 5; k++) {
         if (at === bytes.length) throw Error('Truncated native spline font');
         const byte = bytes[at++];
         if (k === 4 && (byte & 240))
           throw Error('Native spline font integer overflow');
         value += (byte & 127) * multiplier;
         if (!(byte & 128)) {
           if (k && byte === 0) throw Error('Noncanonical native spline font integer');
           return value;
         }
         multiplier *= 128;
       }
       throw Error('Native spline font integer overflow');
     },
     finish() {
       if (at !== bytes.length) throw Error('Trailing native spline font data');
     }
   };
 }
 const number = input => {
   const index = input.uint();
   if (index >= font.numbers.length)
     throw Error('Invalid native spline font scalar');
   return font.numbers[index];
 }, input = stream(font.contours), contours = [];
 let edges = 0;
 for (let i = 0; i < font.contourCount; i++) {
   const count = input.uint();
   if (!count || (edges += count) > 1000000)
     throw Error('Native spline font contour limit');
   const contour = [];
   for (let j = 0; j < count; j++) {
     const point = [number(input), number(input), 0], flags = input.uint();
     if (flags > 7) throw Error('Invalid native spline font flags');
     contour.push({
         point, ha: flags & 2 ? [number(input), number(input), 0] : [0, 0, 0],
         hb: flags & 4 ? [number(input), number(input), 0] : [0, 0, 0], soft: !!(flags & 1)
       });
   }
   contours.push(contour);
 }
 input.finish();
 const characters = stream(font.characters), splines = Object.create(null);
 for (let i = 0; i < font.characterCount; i++) {
   const code = characters.uint();
   if (code > 0x10ffff || code >= 0xd800 && code <= 0xdfff)
     throw Error('Invalid native spline font character');
   const char = String.fromCodePoint(code);
   if (Object.hasOwn(splines, char))
     throw Error('Duplicate native spline font character');
   const advance = number(characters), count = characters.uint();
   if (count > font.contourCount)
     throw Error('Invalid native spline font character');
   const paths = [];
   for (let j = 0; j < count; j++) {
     const index = characters.uint();
     if (index >= contours.length)
       throw Error('Invalid native spline font contour');
     paths.push(contours[index]);
   }
   splines[char] = { advance, contours: paths };
 }
 characters.finish();
 return {version:2,sourceSHA256:font.sourceSHA256,font:font.font,lineHeight:font.lineHeight,baseline:font.baseline,splines};
}
function cachedText(data,text){
 if(!It)return data;const font=It,lines=String(text??'Text').split('\n'),lineHeight=font.lineHeight;
 for(let line=0;line<lines.length;line++){
  let width=0;for(const char of lines[line])width+=(font.splines[char]||font.splines['?'])?.advance||0;
  let x=-width/2;const y=((lines.length-1)/2-line)*lineHeight;
  for(const char of lines[line]){const preset=font.splines[char]||font.splines['?'];if(!preset)continue;const advance=preset.advance,dx=x+advance/2;
   for (const contour of preset.contours) {
     const seq = N(data, true), ids = [];
     for (let i = 0; i < contour.length; i++) {
       for (const vertex of [i, (i + 1) % contour.length])
         if (ids[vertex] === undefined) {
         const p = contour[vertex].point;
         ids[vertex] = F(data, [p[0] + dx, p[1] + y, p[2]]);
       }
       const edge = contour[i], next = O(data, seq, ids[i], ids[(i + 1) % contour.length], edge.ha,
         edge.hb
       );
       if (edge.soft) data.segments[next].soft = true;
     }
   }
   x+=advance;
  }
 }
 let minX=Infinity,minY=Infinity;
 for(const id of Object.keys(data.segments)){
  const cp=P(data,id);
  for(let k=0;k<2;k++){
   const [a,b,c,e]=cp.map(p=>p[k]),A=-a+3*b-3*c+e,B=2*(a-2*b+c),C=b-a,ts=[0,1];
   if(Math.abs(A)<1e-15){if(Math.abs(B)>1e-15)ts.push(-C/B);}
   else{const D=B*B-4*A*C;if(D>=0)ts.push((-B-Math.sqrt(D))/(2*A),(-B+Math.sqrt(D))/(2*A));}
   for(const t of ts)if(t>=0&&t<=1){const v=T(cp,t)[k];if(k===0)minX=Math.min(minX,v);else minY=Math.min(minY,v);}
  }
 }
 if(Number.isFinite(minX)&&Number.isFinite(minY))for(const p of Object.values(data.vertices)){p[0]-=minX;p[1]-=minY;}
 return data;
}

const extrusionProfiles=new Map();let extrusionProfileBytes=0,extrusionProfileToken=0;
function directExtrusionSettings(params){
  return !(params['start cap']!==false&&+params['start fillet']||params['end cap']!==false&&+params['end fillet'])&&Math.abs(+params.offset||0)>1e-9;
}
function reusePlanarExtrusion(token,params){
  if(!token||!directExtrusionSettings(params))return null;
  for(const plan of extrusionProfiles.values())if(plan.token===token){
    const delta=plan.normal.map(x=>x*params.offset);
    return {delta,surface:extrusionMesh(plan,params,delta,true,performance.now())};
  }
  return null;
}
// A degree-two profile already supplies its cycles. Use the same planar
// triangulator with indices into the final boundary, without rebuilding a
// half-edge graph or welding a second copy of every boundary sample.
function orderedExtrusion(profile,params){
 if(!directExtrusionSettings(params))return null;
 const started=performance.now(),points=[],used=new Set(),edges=new Set();
 for(const q of profile.sequences){
   if(!q.closed||q.segments.length<2)return null;
   let vertex=q.first;
   for(const id of q.segments){
     const edge=profile.segments[id];
     if(!edge||edge.boundary||edge.a!==vertex||used.has(vertex)||edges.has(id))return null;
     const cp=P(profile,edge);
     if(A(cp[0],cp[3])<=1e-9)return null;
     points.push(...cp);edges.add(id);used.add(vertex);vertex=edge.b;
   }
   if(vertex!==q.first)return null;
 }
 if(edges.size!==Object.keys(profile.segments).length||!edges.size)return null;
 const plane=ne(points);
 if(!plane?.planar||v(profileNormal(profile),plane.normal)<1-1e-12)return null;
 let scale=1;
 for(const p of points)for(const x of p)scale=Math.max(scale,Math.abs(x));
 if(plane.maxError>128*Number.EPSILON*scale)return null;
 const {normal,u,v:axis}=plane,regions=[],children=new Map(),xyz=[],indices=[],walls=[],ranges=[],parameters=[];
 let minX=Infinity,minY=Infinity,maxX=-Infinity,maxY=-Infinity;
 for(const q of profile.sequences){
   const samples=[],keys=[],poly=[];
   for(const id of q.segments){
     const list=Z(profile,id);
     if(list.length<2)return null;
     for(let i=0;i<list.length-1;i++){
       const p=list[i].position;
       if(A(p,list[i+1].position)===0)return null;
       parameters.push(list[i+1].t);
       keys.push(xyz.length/3);xyz.push(...p);samples.push({p});
       const rel=M(p,plane.origin),x=v(rel,u),y=v(rel,axis);
       poly.push([x,y]);
       minX=Math.min(minX,x);minY=Math.min(minY,y);maxX=Math.max(maxX,x);maxY=Math.max(maxY,y);
     }
   }
   if(poly.length<3)return null;
   let area=0;
   for(let i=1;i+1<poly.length;i++){
     const a=poly[0],b=poly[i],c=poly[i+1];
     area+=(b[0]-a[0])*(c[1]-a[1])-(c[0]-a[0])*(b[1]-a[1]);
   }
   if(area<0){keys.reverse();samples.reverse();poly.reverse();}
   regions.push({component:regions.length,poly,samples,keys,area:Math.abs(area)/2});
 }
 const eps=Math.max(maxX-minX,maxY-minY)*1e-7;
 if(regions.some(r=>r.area<=eps*eps))return null;
 nestPlanarRegions(regions,children,eps);
 for(const region of regions){
   let depth=0;
   for(let parent=region.parentRegion;parent;parent=parent.parentRegion)depth++;
   const ids=region.keys;
   for(let i=0;i<ids.length;i++){
     const a=ids[i],b=ids[(i+1)%ids.length];
     if(depth%2)walls.push(b,a);else walls.push(a,b);
   }
   if(depth%2)continue;
   const loops=[region,...children.get(region)||[]],start=indices.length/3;
   try{d.triangulatePlanar(loops,{},0,indices,null);}
   catch{return null;} // Ambiguous or intersecting contours need the general resolver.
   ranges.push([start,indices.length/3-start]);
 }
 const plan={positions:Float64Array.from(xyz),indices:Uint32Array.from(indices),
   walls:Uint32Array.from(walls),normal,ends:[],ranges,cells:edges.size+2*ranges.length};
 // The main thread validates the source revision, occurrence frame and worker identity.
 cacheExtrusionPlan(Symbol(),plan);
 const delta=normal.map(x=>x*params.offset);
 return {delta,parameters:Float64Array.from(parameters),profileToken:plan.token,surface:extrusionMesh(plan,params,delta,false,started)};
}
// A cage of two matching planar ring sets and straight transverse spans
// determines its cells without a cycle search. Prove the whole incidence
// graph and control offsets on every resolution, including after HASH open.
// Any loose span, partial Border, deformed control or ambiguity falls back.
function translatedRingCells(data){return requireSplineWasm().translatedRingCells(data);}
function extrusionCage(profile,params,delta,ends=[]){
 const data=E(profile.approximation);
 vt(data,profile,'bottom:');vt(data,profile,'top:');
 for(const id of Object.keys(profile.vertices)){
   const p=profile.vertices[id];
   data.vertices['top:'+id]=[p[0]+delta[0],p[1]+delta[1],p[2]+delta[2]];
 }
 for(const id of Object.keys(profile.segments)){
   const top=data.segments['top:'+id];
   top.ha=top.ha.slice();top.hb=top.hb.slice();
   if(params['start cap']===false)data.segments['bottom:'+id].boundary=true;
   if(params['end cap']===false)data.segments['top:'+id].boundary=true;
 }
 const boundary=new Set(ends);
 for(const id of Object.keys(profile.vertices)){
   const edge=O(data,N(data),'bottom:'+id,'top:'+id);
   data.segments[edge].boundary=boundary.has(id);
 }
 return data;
}
function cacheExtrusionPlan(key,plan){
  const bytes=(key.length||0)*2+plan.positions.byteLength+plan.indices.byteLength+plan.walls.byteLength;
  if (bytes <= 16 * 1024 * 1024) {
    plan.token = ++extrusionProfileToken;
    extrusionProfiles.set(key, { ...plan, bytes });
    extrusionProfileBytes += bytes;
    while (extrusionProfileBytes > 16 * 1024 * 1024 || extrusionProfiles.size > 8) {
      const oldest = extrusionProfiles.keys().next().value;
      extrusionProfileBytes -= extrusionProfiles.get(oldest).bytes;
      extrusionProfiles.delete(oldest);
    }
  }
}
function planarExtrusion(profile,params){
 if(!directExtrusionSettings(params))return null;
 const started=performance.now(),key=frameValueKey(profile);let plan=extrusionProfiles.get(key),reused=!!plan;
 if(!plan){
  const points = [];
  for (const id of Object.keys(profile.segments))
    points.push(...P(profile, id));
  const plane = ne(points);
  if (!plane?.planar || v(profileNormal(profile), plane.normal) < 1 - 1e-12)
    return null;
  let scale=1;for(const p of points)for(const x of p)scale=Math.max(scale,Math.abs(x));if(plane.maxError>128*Number.EPSILON*scale)return null;
  const fills=ConstructedSurface.sourceCaps(profile,key);if(!fills)return null;
  const uses=new Map();for(const f of fills)for(const loop of f.loops)for(const ref of loop)uses.set(ref.edge,(uses.get(ref.edge)||0)+1);
  const unfilled=Object.keys(profile.segments).filter(id=>!uses.has(id)),degree=new Map();
  for(const e of Object.values(profile.segments))for(const id of [e.a,e.b])degree.set(id,(degree.get(id)||0)+1);
  if([...degree.values()].some(n=>n>2)||[...uses.values()].some(n=>n!==1))return null;
  // Only open chains may lack a cap. Uncertified closed contours use Spline Patch.
  const incoming = new Set(), outgoing = new Set();
  for (const id of unfilled) {
    const e = profile.segments[id];
    if (outgoing.has(e.a) || incoming.has(e.b)) return null;
    outgoing.add(e.a);
    incoming.add(e.b);
  }
  const adjacency = new Map();
  for (const id of unfilled) {
    const e = profile.segments[id];
    for (const v of [e.a, e.b]) {
      if (!adjacency.has(v)) adjacency.set(v, []);
      adjacency.get(v).push(id);
    }
  }
  const seen = new Set();
  for (const seed of unfilled) {
    if (seen.has(seed)) continue;
    let open = false;
    const stack = [seed];
    while (stack.length) {
      const id = stack.pop();
      if (seen.has(id)) continue;
      seen.add(id);
      const e = profile.segments[id];
      for (const v of [e.a, e.b]) {
        open ||= degree.get(v) === 1;
        for (const next of adjacency.get(v) || [])
          if (!seen.has(next)) stack.push(next);
      }
    }
    if (!open) return null;
  }
  const samples = new Map(Object.keys(profile.segments).map(id => [id, Z(profile, id)]));
  for (const list of samples.values())
    if (list.length < 2 || list.some((q, i) => i && A(q.position, list[i - 1].position) === 0))
    return null;
  const positions = [], indices = [], keys = new Map(), walls = [], ranges = [];
  const point = (key, p) => {
    if (key !== null && keys.has(key)) return keys.get(key);
    const id = positions.length / 3;
    positions.push(...p);
    if (key !== null) keys.set(key, id);
    return id;
  }, edgeIds = new Map();
  for (const [id, list] of samples) {
    const e = profile.segments[id];
    edgeIds.set(id,
      list.map((q, i) => point(i === 0 ? 'v:' + e.a : i === list.length - 1 ? 'v:' + e.b : 's:' + id +
            ':' + i, q.position))
    );
  }
  for(const fill of fills){
   const cell = d.cell(profile, fill, profile.approximation?.angle || 10, id => samples.get(id)),
     boundary = new Map(cell.boundary.map(([key, id]) => [id, key])), map = [];
   for(let i=0;i<cell.positions.length/3;i++)map.push(point(boundary.get(i)??null,Array.from(cell.positions.subarray(i*3,i*3+3))));
   let sign = 0;
   for (let i = 0; i < cell.indices.length && !sign; i += 3) {
     const [a, b, c] = Array.from(cell.indices.subarray(i, i + 3),
       j => Array.from(cell.positions.subarray(j * 3, j * 3 + 3))
     );
     const dot = v(y(M(b, a), M(c, a)), plane.normal);
     if (Math.abs(dot) > 1e-18) sign = Math.sign(dot);
   }
   if (!sign) return null;
   const start = indices.length / 3;
   for (let i = 0; i < cell.indices.length; i += 3) {
     const a = map[cell.indices[i]], b = map[cell.indices[i + 1]], c = map[cell.indices[i + 2]];
     indices.push(a, sign > 0 ? b : c, sign > 0 ? c : b);
   }
   ranges.push([start, indices.length / 3 - start]);
   for (const loop of fill.loops)
     for (const ref of loop) {
     let ids = edgeIds.get(ref.edge);
     if (ref.reversed !== (sign < 0)) ids = ids.slice().reverse();
     for (let i = 1; i < ids.length; i++) walls.push(ids[i - 1], ids[i]);
   }
  }
  for(const id of unfilled){const ids=edgeIds.get(id);for(let i=1;i<ids.length;i++)walls.push(ids[i-1],ids[i]);}
  plan = {
    positions: Float64Array.from(positions),
    indices: Uint32Array.from(indices),
    walls: Uint32Array.from(walls),
    normal: plane.normal,
    ends: [...degree].filter(([, n]) => n === 1).map(([id]) => id),
    ranges,
    cells: Object.keys(profile.segments).length + 2 * fills.length
  };
  cacheExtrusionPlan(key,plan);
 }
 const delta=plan.normal.map(x=>x*params.offset),data=E(profile.approximation),top=I(profile);
 for(const p of Object.values(top.vertices))for(let k=0;k<3;k++)p[k]+=delta[k];
 vt(data,profile,'bottom:');vt(data,top,'top:');
 for (const id of Object.keys(profile.segments)) {
   if (params['start cap'] === false)
     data.segments['bottom:' + id].boundary = true;
   if (params['end cap'] === false) data.segments['top:' + id].boundary = true;
 }
 const ends = new Set(plan.ends);
 for (const id of Object.keys(profile.vertices)) {
   const edge = O(data, N(data), 'bottom:' + id, 'top:' + id);
   data.segments[edge].boundary = ends.has(id);
 }
 return {data,profileToken:plan.token,surface:extrusionMesh(plan,params,delta,reused,started)};
}
function extrusionMesh(plan,params,delta,reused,started){
 const startCap=params['start cap']!==false,endCap=params['end cap']!==false,reverse=params.offset<0,count=plan.positions.length/3;
 const vertices = new Float32Array(count * 6),
   indices = new Uint32Array(plan.indices.length * (Number(startCap) + Number(endCap)) +
     plan.walls.length * 3), boundsMin = [Infinity, Infinity, Infinity],
   boundsMax = [-Infinity, -Infinity, -Infinity];
 for(let at=0;at<plan.positions.length;at+=3)for(let k=0;k<3;k++){
   const x=plan.positions[at+k],y=x+delta[k];vertices[at+k]=x;vertices[plan.positions.length+at+k]=y;
   boundsMin[k]=Math.min(boundsMin[k],x,y);boundsMax[k]=Math.max(boundsMax[k],x,y);
 }
 let at=0;const triangle=(a,b,c)=>{indices[at++]=a;indices[at++]=reverse?c:b;indices[at++]=reverse?b:c;};
 for (let i = 0; i < plan.indices.length; i += 3) {
   const a = plan.indices[i], b = plan.indices[i + 1], c = plan.indices[i + 2];
   if (startCap) triangle(a, c, b);
   if (endCap) triangle(a + count, b + count, c + count);
 }
 for(let i=0;i<plan.walls.length;i+=2){const a=plan.walls[i],b=plan.walls[i+1];triangle(a,b,b+count);triangle(a,b+count,a+count);}
 return {
   vertices,
   indices,
   boundsMin,
   boundsMax,
   nativeExact: true,
   tasks: new Uint8Array(0),
   packets: new Float32Array(0),
   report: {
     backend: 'planar-extrude',
     cells: plan.cells - (2 - Number(startCap) - Number(endCap)) * plan.ranges.length,
     gpuCells: 0,
     cpuCells: 0,
     vertices: vertices.length / 3,
     triangles: indices.length / 3,
     profileReused: reused,
     buildMs: performance.now() - started,
     diagnostics: {
       generatedFamily: 'extrude', directPlanar: true, independentSources: 1, cycleSearchComplete: true,
       candidateCapReached: false
     }
   }
 };
}
  const zt = new Set(["cube", "cylinder", "tube", "sphere", "capsule", "nut", "washer", "bolt"]);
  function qt(e, t) {
    return {
      ...t,
      w: t["side 1"],
      h: t["side 2"],
      sizeX: t["size x"],
      sizeY: t["size y"],
    sizeZ: t["size z"], d1: t["outer diameter"], d2: t["inner diameter"],
    cylinderHeight: t["cylinder height"], totalHeight: t["total height"],
    startDiameter: t["start diameter"], endDiameter: t["end diameter"], boreDiameter: t["bore diameter"],
    approximation: t["angle approximation"],
    kind: {
      regular: "hex", flange: "flange", "self-locking": "nyloc", high: "high", "T-slot slide": "tslide",
      "rivet nut": "rivet", "rivet nut CSK": "rivet_csk"
    }[t.type],
    standard: "washer" === e ? String(t.type).replaceAll(" ", "") :
      Object.keys(ge).find(e => ge[e].label === t.type) || t.type }
}
function Et(e, t) {
  const n = qt(e, t);
  if ("nut" === e) {
    const e = He(n.kind || "hex"), r = e.includes(t.size) ? t.size : e.includes("M6") ? "M6" : e[0]
      ;
      const tables = {
        hex: we, flange: ke, nyloc: Se, high: Ae, rivet: ze, rivet_csk: qe, tslide: Ie, tswivel: je,
        insert: Ee
      };
      return { sizes: e, size: r, dimensions: { ...(tables[n.kind || "hex"] || we)[r] } }
    }
    if ("washer" === e) {
      const e = Ue(n.standard), r = e.includes(t.size) ? t.size : e.includes("M6") ? "M6" : e[0];
      return { sizes: e, size: r, dimensions: { ...(Fe[n.standard] || Fe.DIN125)[r] } }
    }
    return "bolt" === e ? (ye(n),
      {
        sizes: be(n.standard),
        size: n.size,
        lengths: ve(n),
        length: n.length,
        dimensions: Object.fromEntries(["d", "head", "h", "drive", "depth", "pitch"].map(
            (k, i) => [k, ge[n.standard].rows[n.size][i]]
          ))
      }) : null
  }
let It=null;function primitivePivot(type,params){
    if ([
        'spline', 'square', 'circle', 'polyhedron', 'text', 'helix', 'gear', 'pulley', 'cube', 'cylinder',
        'tube', 'sphere', 'capsule', 'nut', 'washer', 'bolt', 'car', 'tree', 'human', 'lathe'
      ].includes(type))
      return [0, 0, 0];
    return null;
  }
// Keep each surviving directed run in order. A removed span can cut a sequence
// in two, including across the stored start of a closed loop.
function repairSplineSequences(data,replacements=new Map()){
  const sequences=[];
  for(const seq of data.sequences){
    const runs=[];let last=null;
    for(const old of seq.segments){
      const id=replacements.get(old)||old,edge=data.segments[id];
      if(!edge)continue;
      if(!last||last.b!==edge.a)runs.push([]);
      runs.at(-1).push(id);last=edge;
    }
    if(!runs.length)continue;
    if(seq.closed&&runs.length>1&&last.b===data.segments[runs[0][0]].a)runs[0]=runs.pop().concat(runs[0]);
    for(const [i,segments] of runs.entries()){
      const next=i?{id:j(data,'q')}:seq;
      next.segments=segments;sequences.push(next);
      for(const id of segments)data.segments[id].sequence=next.id;
    }
  }
  data.sequences=sequences;K(data);
}
function splineSpanKey(data,edge){
  const {a,b,ha=[0,0,0],hb=[0,0,0]}=edge,forward=a<b,ends=forward?[a,b]:[b,a];
  if(!rt(data.vertices[a],data.vertices[b],ha,hb))ends.push(...(forward?[ha,hb]:[hb,ha]));
  return JSON.stringify(ends);
}
function mergeEditedSplineSpans(data,changed){
  if(!changed.size)return;
  // Parallel cubic arcs can bound a real lens. Merge only equal control nets
  // (up to reversal), or two monotone parameterizations of the same line.
  const endpoints=new Set(),known=new Map();
  for(const id of changed){const edge=data.segments[id];endpoints.add(edge.a);endpoints.add(edge.b);}
  for(const edge of Object.values(data.segments)){
    if(!changed.has(edge.id)&&endpoints.has(edge.a)&&endpoints.has(edge.b))known.set(splineSpanKey(data,edge),edge);
  }
  for(const id of changed){
    const edge=data.segments[id],identity=splineSpanKey(data,edge),prior=known.get(identity);
    if(!prior){known.set(identity,edge);continue;}
    if(edge.boundary)prior.boundary=true;
    if(edge.soft)prior.soft=true;
    const angle=Math.min(edge.approximation?.angle??data.approximation.angle,prior.approximation?.angle??data.approximation.angle);
    if(angle!==(prior.approximation?.angle??data.approximation.angle))prior.approximation={angle};
    delete data.segments[id];
  }
}
// Invert a de Casteljau subdivision when the two spans really are portions of
// one cubic. At a stationary join use the second or third derivative ratio.
function unsplitCubic(left,right){
  const origin=left[0],L=left.map(p=>M(p,origin)),R=right.map(p=>M(p,origin));
  const scale=Math.max(...L.map(x),...R.map(x)),tolerance=128*Number.EPSILON*scale;
  let leftDiff=L,rightDiff=R;
  for(let order=1;order<=3;order++){
    leftDiff=leftDiff.slice(1).map((p,i)=>M(p,leftDiff[i]));
    rightDiff=rightDiff.slice(1).map((p,i)=>M(p,rightDiff[i]));
    const incoming=x(leftDiff.at(-1)),outgoing=x(rightDiff[0]);
    if(Math.min(incoming,outgoing)<=tolerance)continue;
    const l=incoming**(1/order),r=outgoing**(1/order),t=l/(l+r);
    if(!(t>0&&t<1))continue;
    const ha=b(L[1],1/t),hb=b(M(R[2],R[3]),1/(1-t));
    const candidate=[L[0],ha,g(R[3],hb),R[3]],[p,q]=oe(candidate,t);
    if(p.every((v,k)=>A(v,L[k])<=tolerance)&&q.every((v,k)=>A(v,R[k])<=tolerance))
      return [left[0],g(left[0],ha),g(right[3],hb),right[3]];
  }
  return null;
}
function deleteSplineElements(data,{vertices=[],segments=[]}={}){
  const selected=new Set(vertices),cuts=new Set(segments),remove=new Set(cuts),stars=new Map(),starts=[];
  for(const id of selected)stars.set(id,[]);
  for(const edge of Object.values(data.segments)){
    if(!selected.has(edge.a)&&!selected.has(edge.b))continue;
    remove.add(edge.id);stars.get(edge.a)?.push(edge);stars.get(edge.b)?.push(edge);
    if(selected.has(edge.a)!==selected.has(edge.b))starts.push(edge);
  }
  const visited=new Set(),replacements=new Map(),created=new Set();
  for(const first of starts){
    if(visited.has(first.id)||cuts.has(first.id))continue;
    const forward=selected.has(first.b),start=forward?first.a:first.b;
    let edge=first,end=forward?first.b:first.a,boundary=!!edge.boundary,soft=!!edge.soft,angle=edge.approximation?.angle??data.approximation.angle;
    let cubic=first.ha.some(Boolean)||first.hb.some(Boolean)?P(data,first):null;
    if(cubic&&!forward)cubic.reverse();
    while(selected.has(end)){
      const star=stars.get(end);
      if(star.length!==2)break;
      const next=star[0]===edge?star[1]:star[0];
      if(cuts.has(next.id))break;
      if(cubic){const points=P(data,next);cubic=unsplitCubic(cubic,next.a===end?points:points.reverse());}
      edge=next;end=edge.a===end?edge.b:edge.a;
      boundary||=!!edge.boundary;soft||=!!edge.soft;
      angle=Math.min(angle,edge.approximation?.angle??data.approximation.angle);
    }
    if(selected.has(end)||end===start)continue;
    visited.add(edge.id);
    const id=j(data,'s'),handle=edge.a===end?edge.ha:edge.hb;
    const bridge=forward?{...first,id,b:end,hb:handle.slice()}:{...first,id,a:end,ha:handle.slice()};
    if(cubic){
      if(!forward)cubic.reverse();
      bridge.ha=M(cubic[1],cubic[0]);bridge.hb=M(cubic[2],cubic[3]);
    }
    Object.assign(bridge,{boundary,soft,approximation:{angle}});
    data.segments[id]=bridge;replacements.set(first.id,id);created.add(id);
  }
  for(const id of remove)delete data.segments[id];
  mergeEditedSplineSpans(data,created);
  repairSplineSequences(data,replacements);
  return {vertices:[...selected],segments:[...remove]};
}
function weldSplineVertices(data,target,source){
  if(target===source||!data.vertices[target]||!data.vertices[source])return target;
  // A cubic returning to its start can enclose area when its handles are
  // independent. Split it before welding so the lobe has two valid endpoints.
  data.vertices[source]=data.vertices[target].slice();
  for(const edge of Object.values(data.segments)){
    if(!(edge.a===source&&edge.b===target||edge.a===target&&edge.b===source))continue;
    if(x(y(edge.ha,edge.hb))>128*Number.EPSILON*x(edge.ha)*x(edge.hb))Q(data,edge.id,.5);
  }
  const changed=new Set();
  for(const edge of Object.values(data.segments)){
    if(edge.a!==source&&edge.b!==source)continue;
    if(edge.a===source)edge.a=target;
    if(edge.b===source)edge.b=target;
    if(edge.a===edge.b)delete data.segments[edge.id];else changed.add(edge.id);
  }
  if(data.freeHandles?.[source]&&!data.freeHandles[target])data.freeHandles[target]=data.freeHandles[source];
  mergeEditedSplineSpans(data,changed);repairSplineSequences(data);
  return target;
}
  return e && (At = e),
  {
    planarExtrusion,orderedExtrusion,extrusionCage,translatedRingCells,
    reusePlanarExtrusion,
    primitivePivot,
    createSplineData: E,
    cloneSplineData: I,
    addSplineVertex: F,
    addSplineSequence: N,
    addSplineSegment: O,
    segmentPoints: P,
    cubicPoint: T,
    cubicDerivative: C,
    sampleSplineSegment: Z, splineBreaks,
    approximateSpline: $,
    splitSplineSegment: Q,
deleteSplineElements,weldSplineVertices,setSplineSoft:function(e,t,n=!0,r=null){
    const s = new Set(t), o = new Map;
    for (const t of s) e.vertices[t] && o.set(t, []);
    for (const t of Object.values(e.segments))
      o.get(t.a)?.push({ s: t, side: "a", incoming: !1, other: t.b, key: "ha" }),
    o.get(t.b)?.push({ s: t, side: "b", incoming: !0, other: t.a, key: "hb"
  });
for (const [t, s] of o) {
  for (const e of s) e.s.soft = !!n;
  if (n) J(e, t, s, r);
  else for (const e of s) e.s[e.key] = [0, 0, 0]
}
},
setSegmentsAsSequence: function(e, t) {
let n = [...new Set((t || []).filter(t => e.segments[t]))];
if (!n.length) return { ok: !1,
    reason: "no-segments" };
  let r = new Set(n), s = new Map, o = (e, t) => {
    let n = s.get(e);
    n || s.set(e, n = []), n.push(t)
  };
  for (let t of n) {
    let n = e.segments[t];
    o(n.a, t), o(n.b, t) }
  if ([...s.values()].some(e => e.length > 2))
    return { ok: !1, reason: "branched-selection" }
;let a=[...s].filter(([,e])=>1===e.length).map(([e])=>e);if(0!==a.length&&2!==a.length)return{ok:!1,reason:"disconnected-selection"}
    ;
    let i = e.segments[n[0]], l = i.sequence,
      c = a.find(e => e === i.a) || a.find(e => e === i.b) || a[0] || i.a, u = [],
      h = [], f = new Set, d = c;
    for (; u.length < n.length;) {
      let t = (s.get(d) || []).find(e => !f.has(e));
      if (!t) break;
      let n = e.segments[t], r = n.a !== d;
      u.push(t), h.push(r),
      f.add(t), d = r ? n.a : n.b
    }
    if (u.length !== n.length) return { ok: !1, reason: "disconnected-selection" };
    let p = 0 === a.length && d === c, m = e.sequences.slice(), g = m.find(e => e.id === l);
    if (!g) return { ok: !1, reason: "missing-sequence" }
    ;
    for (let t = 0; t < u.length; t++)
      if (h[t]) {
      let n = e.segments[u[t]], r = n.a, s = n.ha;
      n.a = n.b, n.b = r, n.ha = n.hb, n.hb = s
    }
    let M = e => {
      let t = [], n = [];
      for (let s of e.segments) r.has(s) ? (n.length && t.push(n), n = []) : n.push(s);
      return n.length && t.push(n),
      e.closed && t.length > 1 && !r.has(e.segments[0]) && !r.has(e.segments.at(-1)) &&
        (t[0] = t.at(-1).concat(t[0]), t.pop()),
      t
    }, b = [];
    for (let t of m) {
      if (!t.segments.some(e => r.has(e))) {
        b.push(t);
        continue }
      let n = M(t);
      if (t.id === l) {
        g.segments = u, g.closed = p,
        g.first = e.segments[u[0]].a;
        for (let t of u) e.segments[t].sequence = g.id;
        b.push(g);
        for (let t of n) {
          let n = { id: j(e, "q"), segments: t, closed: !1, first: e.segments[t[0]].a };
          for (let r of t) e.segments[r].sequence = n.id;
          b.push(n)
        }
      } else if (n.length) {
        t.segments = n.shift(), t.closed = !1, t.first = e.segments[t.segments[0]].a;
        for (let n of t.segments) e.segments[n].sequence = t.id;
        b.push(t);
        for (let t of n) {
          let n = { id: j(e, "q"), segments: t, closed: !1, first: e.segments[t[0]].a }
          ;
          for (let r of t) e.segments[r].sequence = n.id;
          b.push(n)
        }
      }
    }
    return e.sequences = b, { ok: !0, sequence: g.id, segments: u.slice(), closed: p }
  }, resolveSplineTopology: se, validateSpline: ae, createParametricSplineData: et,
  buildExtrudeSplineCage: he,
  buildExtrudeFilletSplineCage: nt, buildOpenExtrudeSplineCage: tt, buildLatheSplineCage: lt,
  buildSweepSplineCage: xt, createSplineSurfaceBuilder: f,
  createSplinePlanarTools: p, createParametricCageData: Ze, nutSizeOptions: He,
  washerSizeOptions: Ue, normalizeScrewParams: ye, screwSizeOptions: be, screwLengthOptions: ve,
  buildSplineSurface: d, scalarBezier: At, merge: kt,
  primitive: function(e, t) {
    const n = qt(e, t), r = Et(e, t);
    r && (n.size = r.size, r.length && (n.length = r.length));
    const data = zt.has(e) ? Ze(e, n) : et(e, n);
    const offset = e === "square" ? [n.w, n.h, 0] :
      e === "cube" ? [n.sizeX ?? n.size, n.sizeY ?? n.size, n.sizeZ ?? n.size] :
      e === "cylinder" || e === "tube" ? [0, n.height, 0] : null;
    if (offset)
      for (const p of Object.values(data.vertices))
      for (let k = 0; k < 3; k++) p[k] += .5 * Math.max(0, +offset[k] || 0);
    return data;
  },
  generate: function(e, t, n, axis=null) {
    const r = t[0];
    if (!r) throw Error("Choose a spline profile");
    if ("spline_patch" === e) return kt(t);
    if ("lathe" === e)
      return t.length === 1 ? lt(r, n, axis) : kt(t.map(input => lt(input, n, axis)));
    if ("extrude" === e && t.length > 1)
      return kt(t.map(input => this.generate(e, [input], n)));
    if ("sweep" === e) {
      if (!t[1]) throw Error("Sweep needs two splines");
      return xt(r, t[1], null, n.movement)
    }
    const s = se(r),
      o = profileNormal(r).map(e => e * (+n.offset || 0)),
      caps = { startCap: n["start cap"] !== false, endCap: n["end cap"] !== false },
      startSize = caps.startCap ? n["start fillet"] : 0, endSize = caps.endCap ? n["end fillet"] : 0;
    return startSize || endSize ? nt(r, {
    offset: n.offset, startSize, endSize, startType: n["start fillet type"], endType: n["end fillet type"],
    ...caps }).data : (s.planarContours.length ? he(r, o, caps) : tt(r, o, s, caps)).data
}, catalogue: Et, transformWholeSplineData: u,
  valueKey: frameValueKey, classifySurfaceCell,
  takeGeneratedCells: data => {
    const cells = generatedCellPlans.get(data);
    generatedCellPlans.delete(data);
    return cells;
  }, matrix: e => (new o).fromArray(e), decodeTextFont, setFont: e => {
    It = decodeTextFont(e); }, attachWasm: b => { splineWasmBridge = b; }, SurfaceBuilder: n, FrameCubicFit: X, FrameOutline: G }
}
export function createSplineGeneratorsOracle({ wasmCore } = {}) {
  const K = FrameSplineKernel(frameCubicNumber);
  if (wasmCore) K.attachWasm(wasmCore);
  function directExtrusions(inputs,params){
   const parts=[];for(const input of inputs){const part=K.planarExtrusion(input,params);if(!part)return null;parts.push(part);}
   if(parts.length===1)return parts[0];
   const boundsMin=[0,1,2].map(k=>parts.reduce((v,p)=>Math.min(v,p.surface.boundsMin[k]),Infinity)),boundsMax=[0,1,2].map(k=>parts.reduce((v,p)=>Math.max(v,p.surface.boundsMax[k]),-Infinity));
   const vertices=new Float32Array(parts.reduce((sum,p)=>sum+p.surface.vertices.length,0)),indices=new Uint32Array(parts.reduce((sum,p)=>sum+p.surface.indices.length,0));let v=0,i=0;
   for(const p of parts){vertices.set(p.surface.vertices,v);for(const id of p.surface.indices)indices[i++]=id+v/3;v+=p.surface.vertices.length;}
   const surface = {
     ...parts[0].surface,
     vertices,
     indices,
     boundsMin,
     boundsMax,
     report: {
       ...parts[0].surface.report,
       cells: parts.reduce((n, p) => n + p.surface.report.cells, 0),
       vertices: vertices.length / 3,
       triangles: indices.length / 3,
       profileReused: parts.every(p => p.surface.report.profileReused),
       diagnostics: { ...parts[0].surface.report.diagnostics, independentSources: parts.length }
     }
   };
   const sources=parts.map(p=>p.data);return {data:K.merge(sources),sources,surface};
  }
  return {
    K,
    directExtrusions,
    generate(type, inputs, params = {}, axis = null, direct = false) {
      if (type === "extrude" && direct && inputs.length) {
        const d = directExtrusions(inputs, params);
        if (d) return d;
      }
      const independent = (type === "extrude" || type === "lathe") && inputs.length > 1;
      const sources = independent ? inputs.map(inp => K.generate(type, [inp], params, axis)) : null;
      const data = sources ? K.merge(sources) : K.generate(type, inputs, params, axis);
      let resolved = null;
      if (sources) {
        const plans = sources.map(sd => K.takeGeneratedCells(sd) || K.buildSplineSurface.resolve(sd));
        resolved = {
          fills: plans.flatMap((p, i) => p.fills.map((f, j) => ({
            ...f, id: "source:" + i + ":" + j,
            loops: f.loops.map(loop => loop.map(r => ({ ...r, edge: "c" + i + ":" + r.edge })))
          }))),
          diagnostics: {
            generatedFamily: plans.every(p => p.diagnostics.generatedFamily === type) ? type : undefined,
            constructionSources: plans.filter(p => p.diagnostics.generatedFamily).length,
            independentSources: sources.length,
            cycleSearchComplete: plans.every(p => p.diagnostics.cycleSearchComplete),
            candidateCapReached: plans.some(p => p.diagnostics.candidateCapReached)
          }
        };
      } else {
        resolved = K.takeGeneratedCells(data) || null;
      }
      return { data, sources, resolved, surface: null };
    }
  };
}

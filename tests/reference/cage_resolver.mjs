// Verbatim frozen JS reference oracle extracted from index.html (commit 2e02964)
// before moving the spatial cage topology resolver and translatedRingCells into shared C++23.
// Used solely by tests to verify bit-exact parity of the C++23 module.

const frameValueKey = value => {
  if (value === null || typeof value !== "object") return JSON.stringify(value);
  if (Array.isArray(value)) return "[" + value.map(frameValueKey).join(",") + "]";
  const keys = Object.keys(value).sort();
  return "{" + keys.map(k => JSON.stringify(k) + ":" + frameValueKey(value[k])).join(",") + "}";
};

export function createCageResolverOracle({ wasmCore = null } = {}) {
  const globalThisWasm = () => wasmCore || globalThis.frameWasm;
  function requireSplineWasm() {
    const b = globalThisWasm();
    if (!b || typeof b.splineAdaptiveBreaks !== "function") throw Error("Frame WASM spline sampler unavailable");
    return b;
  }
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
  const n = { SurfacePatch: { tangentVector } };
  const St = new Map;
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
function splineSpanKey(data,edge){
  const {a,b,ha=[0,0,0],hb=[0,0,0]}=edge,forward=a<b,ends=forward?[a,b]:[b,a];
  if(!rt(data.vertices[a],data.vertices[b],ha,hb))ends.push(...(forward?[ha,hb]:[hb,ha]));
  return JSON.stringify(ends);
}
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
function h(){
    const e = (e, t) => 2 === e.length ? [e[0] + t[0], e[1] + t[1]] : [e[0] + t[0], e[1] + t[1],
      e[2] + t[2]
    ],
      t = (e, t) => 2 === e.length ? [e[0] - t[0], e[1] - t[1]] : [e[0] - t[0], e[1] - t[1], e[2] - t[2]],
      n = (e, t) => 2 === e.length ? [e[0] * t, e[1] * t] : [e[0] * t, e[1] * t, e[2] * t],
      r = (e, t) => e[0] * t[0] + e[1] * t[1] + (2 === e.length ? 0 : e[2] * t[2]),
      s = (e, t) => [e[1] * t[2] - e[2] * t[1], e[2] * t[0] - e[0] * t[2], e[0] * t[1] - e[1] * t[0]],
      o = e => Math.hypot(...e), a = e => n(e, 1 / o(e)), i = e => e.slice().reverse().map(e => 1 ^ e)
    ;
    function l(i, l) {
      const c = new Map,
        u = i.nodes.map((e, t) => {
          if (c.has(e.id)) throw Error("Duplicate node id");
          if (c.set(e.id, t), !Array.isArray(e.p) || 3 !== e.p.length || !e.p.every(Number.isFinite))
            throw Error("Invalid position");
          return e.p.slice()
        })
      ;
      if (!u.length) throw Error("Empty cage");
      const h = [1 / 0, 1 / 0, 1 / 0], f = [-1 / 0, -1 / 0, -1 / 0];
      for (const e of u)
        for (let t = 0; t < 3; t++) h[t] = Math.min(h[t], e[t]), f[t] = Math.max(f[t], e[t])
      ;
      const d = Math.max(...f.map((e, t) => e - h[t])) || 1, p = l.tolerance * d,
        m = new Set,
        g = i.edges.map((r, s) => {
          if (m.has(r.id)) throw Error("Duplicate edge id");
          m.add(r.id);
          const a = c.get(r.a), i = c.get(r.b)
        ;
        if (void 0 === a || void 0 === i || a === i)
          throw Error("Unknown endpoint or self-loop");
        const l = t(u[i], u[a]);
        if (o(l) < p) throw Error("Coincident endpoints");
        const h = r.ta ?? l, f = r.tb ?? l
        ;
        if (![h, f].every(e => Array.isArray(e) && 3 === e.length && e.every(Number.isFinite)))
          throw Error("Invalid derivative");
        return {
          id: r.id, a: a, b: i, boundary: !!r.boundary,
          cp: [u[a], e(u[a], n(h, 1 / 3)), t(u[i], n(f, 1 / 3)), u[i]]
        }
    }), M = u.map(() => []), b = e => 1 & e ? g[e >> 1].b : g[e >> 1].a;
  g.forEach((e, t) => {
      M[e.a].push(2 * t), M[e.b].push(2 * t + 1) });
  const v = g.map(e => {
      const n = t(e.cp[3], e.cp[0]), r = o(n);
      return e.cp.every(a => o(s(t(a, e.cp[0]), n)) <= p * r)
    }), y = g.map(e => t(u[e.b], u[e.a])), x = y.map(o), w = new Map;
  return {
    nodes: u,
    edges: g,
    adj: M,
    from: b,
    to: e => b(1 ^ e),
    samples: function(e) {
      const t = g[e >> 1].cp, n = [], axis = y[e >> 1], l2 = r(axis, axis),
        a0 = r(t[1].map((v, k) => v - t[0][k]), axis),
        a1 = r(t[2].map((v, k) => v - t[0][k]), axis);
      if (a0 >= 0 && a1 <= l2 && a0 <= a1 && t.every(p =>
            o(s(p.map((v, k) => v - t[0][k]), axis)) <= l2 * 1e-13))
        return 1 & e ? [t[3], t[0]] : [t[0], t[3]];
      for (let e = 0; e <= l.curveSamples; e++) {
        const r = e / l.curveSamples, s = 1 - r
          ;
          n.push([0, 1, 2].map(e => s * s * s * t[0][e] + 3 * s * s * r * t[1][e] +
                3 * s * r * r * t[2][e] + r * r * r * t[3][e]))
        }
        return 1 & e ? n.reverse() : n
      },
      plane: function(e) {
        const i = e[0];
        let l = null, c = null;
        for (const n of e) {
          const e = t(n, i);
          if (o(e) > p) {
            l = e;
            break }
        }
        if (!l) return null
        ;
        for (const n of e) {
          const e = s(l, t(n, i));
          if (o(e) > p * o(l)) {
            c = a(e);
            break }
        }
        if (!c) return null;
        if (e.some(e => Math.abs(r(c, t(e, i))) > p)) return null;
        const u = c.findIndex(e => Math.abs(e) > 1e-10);
        c[u] < 0 && (c = n(c, -1))
        ;
        const h = a(Math.abs(c[0]) < .8 ? s(c, [1, 0, 0]) : s(c, [0, 1, 0])), f = s(c, h);
        return { n: c, d: r(c, i), project: e => [r(t(e, i), h), r(t(e, i), f)] }
      }, eps: p, scale: d,
      continues: (e, t) => {
        if (!v[e >> 1] || !v[t >> 1]) return !1;
        const n = e * (2 * g.length) + t;
        if (w.has(n)) return w.get(n)
        ;
        const a = y[e >> 1], i = y[t >> 1], l = ((1 & e) == (1 & t) ? 1 : -1) * r(a, i) > 0 &&
          o(s(a, i)) < 1e-9 * x[e >> 1] * x[t >> 1];
        return w.set(n, l), l
      } }
  }
  function c(e, t) {
    return t.reduce((n, r, s) => n + !e.continues(t[(s + t.length - 1) % t.length], r), 0)
  }
  function u(e, t) {
      const n = new Set(t.map(e.from)), r = new Set(t.map(e => e >> 1)),
        s = new Set(t.map(t => {
            const n = e.from(t), r = e.to(t);
            return n < r ? n + ":" + r : r + ":" + n
          }));
      for (const t of n)
        for (const o of e.adj[t]) {
        const t = o >> 1, a = e.edges[t]
        ;
        if (!r.has(t) && n.has(a.a) && n.has(a.b) && !s.has(a.a < a.b ? a.a + ":" + a.b : a.b + ":" + a.a))
          return !0
      }
      return !1
    }
    function h(e, t, n) {
      const r = e.edges.map(() => []), s = e.nodes.map(() => new Map);
      if (n.forEach((n, o) => {
        for (const a of t[n].loops)
          for (let t = 0; t < a.length; t++) {
          const n = a[t], i = a[(t + a.length - 1) % a.length], l = e.from(n), c = i >> 1, u = n >> 1;
          r[u].push({ si: o, sign: 1 & n });
          const h = s[l];
          h.has(c) || h.set(c, []), h.has(u) || h.set(u, []), h.get(c).push(u), h.get(u).push(c)
        }
    }),
  r.some(e => 2 !== e.length))
  return null;
const o = [];
for (let e = 0; e < s.length; e++) {
  const t = s[e];
  if (!t.size || [...t.values()].some(e => 2 !== e.length))
    return null;
  const n = new Set;
  let r = 0;
  for (const e of t.keys())
    if (!n.has(e)) {
    r++;
    const s = [e]
          ;
          for (; s.length;) {
            const e = s.pop();
            n.has(e) || (n.add(e), s.push(...t.get(e)))
          }
        }
        r > 1 && o.push(e)
      }
      const a = n.map(() => []);
      for (const [e, t] of r)
        a[e.si].push([t.si, e.sign === t.sign ? 1 : 0]),
      a[t.si].push([e.si, e.sign === t.sign ? 1 : 0])
      ;
      const i = new Int8Array(n.length).fill(-1);
      let l = 0;
      for (let e = 0; e < n.length; e++) {
        if (i[e] >= 0) continue;
        l++, i[e] = 0;
        const t = [e];
        for (; t.length;) {
          const e = t.pop();
          for (const [n, r] of a[e]) {
            const s = i[e] ^ r;
            if (i[n] < 0) i[n] = s,
          t.push(n);
          else if (i[n] !== s) return null
        }
      }
    }
    return { flip: i, incidence: r, components: l, pinchedVertices: o }
  }
  function f(e, t, n, r) {
    if (!n._partitioned) {
      const s = function(e, t, n, r) {
        const s = e.edges.map((e, t) => t), o = e => {
          for (; s[e] !== e;) s[e] = s[s[e]], e = s[e]
          ;
          return e
        };
        for (const e of t) for (const t of e.edgeIds) s[o(t)] = o(e.edgeIds[0]);
        const a = new Map;
        for (let t = 0; t < e.edges.length; t++) {
          const e = o(t);
          a.has(e) || a.set(e, []), a.get(e).push(t)
        }
        if (a.size < 2) return;
        // Each face belongs to exactly one connected edge component.
        const candidates=new Map();
        for(let k=0;k<t.length;k++){
          const key=o(t[k].edgeIds[0]);
          if(!candidates.has(key))candidates.set(key,[]);
          candidates.get(key).push(k);
        }
        const i = [];
        let l = !1, c = 0, u = !1, h = 0, d = !0
          ;
          for (const [component,r] of a) {
            const s = new Map(r.map((e, t) => [e, t])),
              o = [...new Set(r.flatMap(t => [e.edges[t].a, e.edges[t].b]))],
              p = new Map(o.map((e, t) => [e, t])),
              m = r.map(t => ({ ...e.edges[t], a: p.get(e.edges[t].a), b: p.get(e.edges[t].b)
        })), g = o.map(t => e.nodes[t]), M = g.map(() => []);
    m.forEach((e, t) => {
        M[e.a].push(2 * t), M[e.b].push(2 * t + 1) });
    const b = e => 1 & e ? m[e >> 1].b : m[e >> 1].a, v = { ...e, nodes: g, edges: m, adj: M, from: b,
      to: e => b(1 ^ e)
    }, y = candidates.get(component)||[];
          const x = {},
            w = f(v,
            y.map(e => ({
                  ...t[e], edgeIds: t[e].edgeIds.map(e => s.get(e)),
                  loops: t[e].loops.map(e => e.map(e => 2 * s.get(e >> 1) + (1 & e)))
                })),
            {
              ...n, _partitioned: !0,
              maxSearchNodes: Math.max(100, Math.floor(n.maxSearchNodes / a.size))
            },
            x
          )
          ;
          w ? i.push(...w.map(e => y[e])) : l = !0,
          c += x.searchNodes || 0,
          u ||= !!x.ambiguousSelection,
          d &&= !1 !== x.selectionSearchComplete,
          h += x.score || 0
        }
        return Object.assign(r, {
            searchNodes: c, selectionSearchComplete: d, ambiguousSelection: u,
          independentSearches: a.size, score: h, improvingSolutions: l ? 0 : 1 }),
      l ? null : i
    }(e, t, n, r);
    if (void 0 !== s) return s
  }
  const s = e.edges.map(() => []);
  t.forEach((e, t) => e.edgeIds.forEach(e => s[e].push(t)))
      ;
      if (s.every(a => a.length === 2)) {
        const all = t.map((_, i) => i), shell = h(e, t, all);
        if (shell && (!n.acceptShell || n.acceptShell(all.map(
                (idx, j) => ({
                    planar: t[idx].planar,
                    loops: t[idx].loops.map(loop => (shell.flip[j] ? i(loop) : loop).map(
                        ref => ({ edge: e.edges[ref >> 1].id, reversed: !!(ref & 1) })
                      ))
                  })
              )))) {
          Object.assign(r,
            {
              searchNodes: 0,
              selectionSearchComplete: true,
              improvingSolutions: 1,
              score: t.reduce((v, c) => v + c.cost, 0),
              ambiguousSelection: false,
              forcedSelection: true
            }
          );
          return all;
        }
      }
      const o = new Uint8Array(e.edges.length), a = new Uint8Array(t.length), l = [];
      let c = null, u = 1 / 0, p = 0, m = !1, g = 0, M = null, b = null, v = !1;
      const y = e => !a[e] && t[e].edgeIds.every(e => o[e] < 2), x = new Uint8Array(t.length);
      return function r(f) {
        if (++p > n.maxSearchNodes) return void (m = !0);
        if (f > u) return;
        let d = null, w = 0;
        for (let e = 0; e < o.length; e++)
          if (o[e] < 2) {
          const t = s[e].filter(e => !x[e] && y(e)), n = 2 - o[e];
          if (t.length < n) return;
          (!d || t.length < d.length) && (d = t, w = n)
        }
        if (!d) {
          const r = h(e, t, l)
          ;
          if (r && (!n.acceptShell || n.acceptShell(l.map((n, s) =>
                    ({
                      planar: t[n].planar,
                      loops: t[n].loops.map(t => (r.flip[s] ? i(t) : t).map(
                          t => ({ edge: e.edges[t >> 1].id, reversed: !!(1 & t) })
                        ))
                    }))))) {
            g++;
            const e = l.slice().sort((e, t) => e - t).join(",")
          ;
          if (f < u) c = l.slice(), u = f, M = new Set(c), b = e, v = !1;
          else if (e !== b) {
            v = !0;
            const e = new Set(l);
            for (const t of M) e.has(t) || M.delete(t)
          }
        }
        return
      }
      d.sort((e, n) => t[e].cost - t[n].cost || e - n);
      const S = [];
      for (let e = 0; e <= d.length - w; e++) {
        const n = d[e];
        a[n] = 1,
          l.push(n);
          for (const e of t[n].edgeIds) o[e]++;
          r(f + t[n].cost);
          for (const e of t[n].edgeIds) o[e]--;
          if (l.pop(), a[n] = 0, x[n] = 1, S.push(n), m) break
        }
        for (const e of S) x[e] = 0
      }(0),
      r.searchNodes = p,
      r.selectionSearchComplete = !m,
      r.improvingSolutions = g,
      r.score = u === 1 / 0 ? null : u,
      m ? (r.ambiguousSelection = !0, r.searchLimited = !0, d(e, t, n)) :
        (r.ambiguousSelection = v,
        v ? (r.ignoredAmbiguousCells = c.length - M.size, c.filter(e => M.has(e))) : c)
    }
    function splitOpenComponents(e, t) {
      const parent = e.edges.map((_, i) => i),
        find = x => {
        while (parent[x] !== x) parent[x] = parent[parent[x]], x = parent[x];
        return x
      };
      for (const cand of t)
        for (const eid of cand.edgeIds)
        parent[find(eid)] = find(cand.edgeIds[0]);
      const groups = new Map;
      for (let i = 0; i < e.edges.length; i++) {
        const root = find(i);
        let g = groups.get(root);
        g || groups.set(root, g = []), g.push(i)
      }
      if (groups.size < 2) return null;
      const out = [];
      for (const edgeList of groups.values()) {
        const emap = new Map(edgeList.map((orig, idx) => [orig, idx])),
          verts = [...new Set(edgeList.flatMap(orig => [e.edges[orig].a, e.edges[orig].b]))],
          vmap = new Map(verts.map((orig, idx) => [orig, idx])),
          subEdges = edgeList.map(orig => ({
              ...e.edges[orig], a: vmap.get(e.edges[orig].a), b: vmap.get(e.edges[orig].b)
            })), subNodes = verts.map(orig => e.nodes[orig]), subAdj = subNodes.map(() => []);
        subEdges.forEach((edge, idx) => {
            subAdj[edge.a].push(2 * idx), subAdj[edge.b].push(2 * idx + 1)
          });
        const subFrom = he => 1 & he ? subEdges[he >> 1].b : subEdges[he >> 1].a,
          subG = {
          ...e, nodes: subNodes, edges: subEdges, adj: subAdj, from: subFrom, to: he => subFrom(1 ^ he)
        }, candMap = [];
        t.forEach((cand, idx) => {
            cand.edgeIds.length && emap.has(cand.edgeIds[0]) && candMap.push(idx)
          });
        const subS = candMap.map(idx => ({
              ...t[idx], edgeIds: t[idx].edgeIds.map(eid => emap.get(eid)),
              loops: t[idx].loops.map(loop => loop.map(he => 2 * emap.get(he >> 1) + (1 & he)))
            }));
        out.push({ G: subG, S: subS, candMap })
      }
      return out
    }
    function findOrientConflict(nodeCount, adj, activeLimit) {
      const flip = new Int8Array(nodeCount).fill(-1), parent = new Int32Array(nodeCount).fill(-1),
        depth = new Int32Array(nodeCount);
      for (let start = 0; start < nodeCount; start++) {
        if (flip[start] >= 0 || !adj[start].length) continue;
        flip[start] = 0;
        const q = [start];
        for (let head = 0; head < q.length; head++) {
          const u = q[head];
          for (const [v, diff] of adj[u]) {
            const want = flip[u] ^ diff;
            if (flip[v] < 0) flip[v] = want, parent[v] = u, depth[v] = depth[u] + 1, q.push(v);
            else if (flip[v] !== want) {
              const cycle = new Set;
              let a = u, b = v;
              for (; depth[a] > depth[b];) a < activeLimit && cycle.add(a), a = parent[a];
              for (; depth[b] > depth[a];) b < activeLimit && cycle.add(b), b = parent[b];
              for (; a !== b;)
                a < activeLimit && cycle.add(a), b < activeLimit && cycle.add(b), a = parent[a],
              b = parent[b];
              return a >= 0 && a < activeLimit && cycle.add(a), [...cycle]
            }
          }
        }
      }
      return null
    }
    function solveOpenComponent(G, S, budget, diag) {
      if (!S.length) return [];
      const m = G.edges.length, k = S.length, inc = Array.from({ length: m }, () => []),
        candEdgeSigns = Array.from({ length: k }, () => new Map),
        candCorners = Array.from({ length: k }, () => []), candVerts = Array.from({ length: k }, () => []);
      for (let i = 0; i < k; i++) {
        const vset = new Set, es = candEdgeSigns[i], cs = candCorners[i];
        for (const loop of S[i].loops)
          for (let j = 0; j < loop.length; j++) {
          const he = loop[j], prev = loop[(j + loop.length - 1) % loop.length], eid = he >> 1, peid =
            prev >> 1, v = G.from(he);
          es.set(eid, 1 & he), inc[eid].push(i), cs.push([v, peid, eid]), vset.add(v)
        }
        candVerts[i] = [...vset]
      }
      const isActive = new Uint8Array(k);
      for (let eid = 0; eid < m; eid++)
        if (inc[eid].length > 2) for (const i of inc[eid]) isActive[i] = 1;
      const checkFixedOrient = () => {
        const fixed = [];
        for (let i = 0; i < k; i++) isActive[i] || fixed.push(i);
        const fixedPos = new Int32Array(k).fill(-1);
        fixed.forEach((ci, idx) => {
            fixedPos[ci] = idx });
        const fadj = fixed.map(() => []);
        for (let eid = 0; eid < m; eid++) {
          if (inc[eid].length !== 2) continue;
          const a = fixedPos[inc[eid][0]], b = fixedPos[inc[eid][1]];
          if (a < 0 || b < 0) continue;
          const diff = candEdgeSigns[inc[eid][0]].get(eid) === candEdgeSigns[inc[eid][1]].get(eid) ? 1 : 0;
          fadj[a].push([b, diff]), fadj[b].push([a, diff])
        }
        const flip = new Int8Array(fixed.length).fill(-1), comp = new Int32Array(fixed.length).fill(-1);
        let comps = 0, demoted = !1;
        for (let start = 0; start < fixed.length; start++) {
          if (flip[start] >= 0) continue;
          const cid = comps++, members = [start];
          flip[start] = 0, comp[start] = cid;
          let bad = !1;
          for (let head = 0; head < members.length; head++) {
            const u = members[head];
            for (const [v, diff] of fadj[u]) {
              const want = flip[u] ^ diff;
              if (flip[v] < 0) flip[v] = want, comp[v] = cid, members.push(v);
              else if (flip[v] !== want) bad = !0
            }
          }
          if (bad) {
            demoted = !0;
            for (const idx of members) isActive[fixed[idx]] = 1
          }
        }
        return { fixed, fixedPos, flip, comp, demoted }
      };
      let fo = checkFixedOrient();
      if (fo.demoted) fo = checkFixedOrient();
      const fixed = fo.fixed, active = [];
      for (let i = 0; i < k; i++) isActive[i] && active.push(i);
      if (!active.length) return fixed;
      const fixedEdgeInfo = new Map, fixedCornersAtVert = new Map;
      for (let fi = 0; fi < fixed.length; fi++) {
        const ci = fixed[fi], cid = fo.comp[fi], fl = fo.flip[fi];
        for (const [eid, sign] of candEdgeSigns[ci])
          if (inc[eid].some(j => isActive[j]))
          fixedEdgeInfo.set(eid, { comp: cid, effSign: sign ^ fl });
        for (const [v, peid, eid] of candCorners[ci]) {
          let list = fixedCornersAtVert.get(v);
          list || fixedCornersAtVert.set(v, list = []), list.push([peid, eid])
        }
      }
      const uf = active.map((_, i) => i),
        find = x => {
        while (uf[x] !== x) uf[x] = uf[uf[x]], x = uf[x];
        return x
      },
        union = (a, b) => {
        const ra = find(a), rb = find(b);
        ra !== rb && (uf[rb] = ra)
      }, edgeOwner = new Map, vertOwner = new Map;
      for (let ai = 0; ai < active.length; ai++) {
        const ci = active[ai];
        for (const eid of S[ci].edgeIds) {
          const prev = edgeOwner.get(eid);
          prev === void 0 ? edgeOwner.set(eid, ai) : union(prev, ai)
        }
        for (const v of candVerts[ci]) {
          const prev = vertOwner.get(v);
          prev === void 0 ? vertOwner.set(v, ai) : union(prev, ai)
        }
      }
      const clusterMap = new Map;
      for (let ai = 0; ai < active.length; ai++) {
        const root = find(ai);
        let list = clusterMap.get(root);
        list || clusterMap.set(root, list = []), list.push(active[ai])
      }
      const clusters = [...clusterMap.values()],
        clusterBudget = Math.max(1000, Math.floor(budget / clusters.length)),
        kept = [...fixed];
      let totalNodes = 0, anyAmbiguous = !1, allComplete = !0, anyLimited = !1, totalIgnored = 0;
      for (const clusterCands of clusters) {
        const r = clusterCands.length, localEdges = [], edgeToLocal = new Map, clusterVerts = [], vertToLocal =
          new Map;
        for (let ci = 0; ci < r; ci++) {
          const gci = clusterCands[ci];
          for (const eid of S[gci].edgeIds)
            edgeToLocal.has(eid) || (edgeToLocal.set(eid, localEdges.length), localEdges.push(eid));
          for (const v of candVerts[gci])
            vertToLocal.has(v) || (vertToLocal.set(v, clusterVerts.length), clusterVerts.push(v))
        }
        const elen = localEdges.length, vlen = clusterVerts.length, baseDeg = new Uint8Array(elen),
          edgeFixed = new Array(elen),
          edgeActive = Array.from({ length: elen }, () => []),
          candLocalEdges = Array.from({ length: r }, () => []), candCost = new Float64Array(r),
          vertActiveCorners = Array.from({ length: vlen }, () => []),
          fixedVEdges = clusterVerts.map(v => fixedCornersAtVert.get(v) || []);
        for (let le = 0; le < elen; le++) {
          const fi = fixedEdgeInfo.get(localEdges[le]);
          fi && (baseDeg[le] = 1, edgeFixed[le] = fi)
        }
        for (let ci = 0; ci < r; ci++) {
          const gci = clusterCands[ci];
          candCost[ci] = S[gci].cost;
          for (const [eid, sign] of candEdgeSigns[gci]) {
            const le = edgeToLocal.get(eid);
            candLocalEdges[ci].push(le), edgeActive[le].push({ ci, sign })
          }
          for (const [v, peid, eid] of candCorners[gci])
            vertActiveCorners[vertToLocal.get(v)].push({ ci, peid, eid })
        }
        const deg = new Uint16Array(elen), lockedDeg = new Uint16Array(elen);
        for (let le = 0; le < elen; le++)
          deg[le] = baseDeg[le] + edgeActive[le].length, lockedDeg[le] = baseDeg[le];
        const alive = new Uint8Array(r).fill(1), locked = new Uint8Array(r);
        let unused = 0, dropped = 0, keptCost = 0;
        for (let ci = 0; ci < r; ci++) keptCost += candCost[ci];
        let bestU = 1 / 0, bestDropped = 1 / 0, bestPinched = 1 / 0, bestCost = 1 / 0,
          bestSet = null, common = null, bestKey = "", ambiguous = !1, nodes = 0,
          limited = !1;
        const dropCand = ci => {
          alive[ci] = 0, dropped++, keptCost -= candCost[ci];
          for (const le of candLocalEdges[ci]) 0 === --deg[le] && unused++
        },
          undropCand = ci => {
          alive[ci] = 1, dropped--, keptCost += candCost[ci];
          for (const le of candLocalEdges[ci]) 0 === deg[le]++ && unused--
        },
          lockCand = ci => {
          locked[ci] = 1;
          let ok = !0;
          for (const le of candLocalEdges[ci]) ++lockedDeg[le] > 2 && (ok = !1);
          if (!ok) {
            for (const le of candLocalEdges[ci]) lockedDeg[le]--;
            return locked[ci] = 0, !1
          }
          return !0
        },
          unlockCand = ci => {
          locked[ci] = 0;
          for (const le of candLocalEdges[ci]) lockedDeg[le]--
        },
          newUnused = ci => {
          let cnt = 0;
          for (const le of candLocalEdges[ci]) 1 === deg[le] && cnt++;
          return cnt
        },
          overHits = ci => {
          let cnt = 0;
          for (const le of candLocalEdges[ci]) deg[le] > 2 && cnt++;
          return cnt
        },
          clusterOrientConflict = () => {
          const compToNode = new Map, adj = Array.from({ length: r }, () => []);
          for (let le = 0; le < elen; le++) {
            if (2 !== deg[le]) continue;
            if (0 === baseDeg[le]) {
              let a = null, b = null;
              for (const entry of edgeActive[le])
                if (alive[entry.ci]) {
                if (!a) a = entry;
                else {
                  b = entry;
                  break }
              }
              if (a && b) {
                const diff = a.sign === b.sign ? 1 : 0;
                adj[a.ci].push([b.ci, diff]), adj[b.ci].push([a.ci, diff])
              }
            } else {
              let a = null;
              for (const entry of edgeActive[le])
                if (alive[entry.ci]) {
                a = entry;
                break }
              if (a) {
                const fi = edgeFixed[le];
                let sn = compToNode.get(fi.comp);
                sn === void 0 && (sn = adj.length, compToNode.set(fi.comp, sn), adj.push([]));
                const diff = a.sign === fi.effSign ? 1 : 0;
                adj[a.ci].push([sn, diff]), adj[sn].push([a.ci, diff])
              }
            }
          }
          return findOrientConflict(adj.length, adj, r)
        },
          countPinched = () => {
          let pinched = 0;
          for (let lv = 0; lv < vlen; lv++) {
            const link = new Map,
              add = (a, b) => {
              let la = link.get(a);
              la || link.set(a, la = []), la.push(b);
              let lb = link.get(b);
              lb || link.set(b, lb = []), lb.push(a)
            };
            for (const [a, b] of fixedVEdges[lv]) add(a, b);
            for (const corner of vertActiveCorners[lv])
              alive[corner.ci] && add(corner.peid, corner.eid);
            if (!link.size) continue;
            const seen = new Set;
            let fans = 0;
            for (const eid of link.keys()) {
              if (seen.has(eid)) continue;
              if (++fans > 1) {
                pinched++;
                break }
              const stack = [eid];
              for (; stack.length;) {
                const cur = stack.pop();
                if (seen.has(cur)) continue;
                seen.add(cur);
                for (const nb of link.get(cur)) seen.has(nb) || stack.push(nb)
              }
            }
          }
          return pinched
        };
        (function search() {
            if (++nodes > clusterBudget) return void (limited = !0);
            if (unused > bestU) return;
            let pickEdge = -1, pickSlack = 1 / 0, pickDeg = -1, maxNeed = 0, disjointSum = 0;
            const usedCand = new Uint8Array(r);
            for (let le = 0; le < elen; le++) {
              if (deg[le] <= 2) continue;
              const need = deg[le] - 2;
              if (lockedDeg[le] > 2) return;
              const avail = deg[le] - lockedDeg[le];
              if (avail < need) return;
              const slack = avail - need;
              (slack < pickSlack || slack === pickSlack && deg[le] > pickDeg) &&
                (pickSlack = slack, pickDeg = deg[le], pickEdge = le),
              need > maxNeed && (maxNeed = need);
              let disjoint = !0;
              for (const entry of edgeActive[le])
                if (alive[entry.ci] && !locked[entry.ci] && usedCand[entry.ci]) {
                disjoint = !1;
                break }
              if (disjoint) {
                disjointSum += need;
                for (const entry of edgeActive[le])
                  alive[entry.ci] && !locked[entry.ci] && (usedCand[entry.ci] = 1)
              }
            }
            const minExtra = maxNeed > disjointSum ? maxNeed : disjointSum;
            if (unused === bestU && dropped + minExtra > bestDropped)
              return;
            if (pickEdge < 0) {
              const odd = clusterOrientConflict();
              if (odd) {
                if (unused === bestU && dropped + 1 > bestDropped)
                  return;
                const opts = odd.filter(ci => alive[ci] && !locked[ci]);
                if (!opts.length) return;
                opts.sort((a, b) => newUnused(a) - newUnused(b) || candCost[b] - candCost[a] || a - b);
                const lockedHere = [];
                for (let idx = 0; idx < opts.length; idx++) {
                  const ci = opts[idx];
                  if (dropCand(ci), search(), undropCand(ci), limited)
                    break;
                  if (idx + 1 < opts.length) {
                    if (!lockCand(ci)) break;
                    lockedHere.push(ci) }
                }
                for (const ci of lockedHere) unlockCand(ci);
                return
              }
              const pinched = countPinched(), cmp = unused - bestU ||
                dropped - bestDropped || pinched - bestPinched || keptCost - bestCost;
              if (cmp < 0) {
                bestU = unused, bestDropped = dropped, bestPinched = pinched, bestCost = keptCost,
                bestSet = [];
                for (let ci = 0; ci < r; ci++) alive[ci] && bestSet.push(ci);
                common = new Set(bestSet), bestKey = bestSet.join(","), ambiguous = !1
              } else if (0 === cmp) {
                const cur = [];
                for (let ci = 0; ci < r; ci++) alive[ci] && cur.push(ci);
                const key = cur.join(",");
                if (key !== bestKey) {
                  ambiguous = !0;
                  const curSet = new Set(cur);
                  for (const ci of common) curSet.has(ci) || common.delete(ci)
                }
              }
              return
            }
            const needDrop = deg[pickEdge] - 2, opts = [];
            for (const entry of edgeActive[pickEdge])
              alive[entry.ci] && !locked[entry.ci] && opts.push(entry.ci);
            if (opts.length < needDrop) return;
            opts.sort((a, b) => newUnused(a) - newUnused(b) || overHits(b) - overHits(a) ||
                candCost[b] - candCost[a] || a - b);
            const lockedHere = [];
            for (let idx = 0; idx <= opts.length - needDrop; idx++) {
              const ci = opts[idx];
              if (dropCand(ci), search(), undropCand(ci), limited)
                break;
              if (idx < opts.length - needDrop) {
                if (!lockCand(ci)) break;
                lockedHere.push(ci) }
            }
            for (const ci of lockedHere) unlockCand(ci)
          })();
        if (limited && !bestSet) {
          alive.fill(1), unused = 0, dropped = 0, keptCost = 0;
          for (let ci = 0; ci < r; ci++) keptCost += candCost[ci];
          for (let le = 0; le < elen; le++)
            deg[le] = baseDeg[le] + edgeActive[le].length;
          for (;;) {
            let bestCi = -1, bestNu = 1 / 0, bestOh = -1, bestC = -1;
            for (let ci = 0; ci < r; ci++) {
              if (!alive[ci]) continue;
              const oh = overHits(ci);
              if (!oh) continue;
              const nu = newUnused(ci), c = candCost[ci];
              (bestCi < 0 || nu < bestNu || nu === bestNu && (oh > bestOh ||
                    oh === bestOh && (c > bestC || c === bestC && ci < bestCi))) &&
                (bestCi = ci, bestNu = nu, bestOh = oh, bestC = c)
            }
            if (bestCi < 0) break;
            dropCand(bestCi)
          }
          for (let odd = clusterOrientConflict(); odd; odd = clusterOrientConflict()) {
            const opts = odd.filter(ci => alive[ci]);
            if (!opts.length) break;
            opts.sort((a, b) => newUnused(a) - newUnused(b) || candCost[b] - candCost[a] || a - b),
            dropCand(opts[0])
          }
          bestSet = [];
          for (let ci = 0; ci < r; ci++) alive[ci] && bestSet.push(ci)
        }
        totalNodes += nodes;
        if (limited)
          anyLimited = !0,
          anyAmbiguous = !0,
          allComplete = !1,
          bestSet && kept.push(...bestSet.map(ci => clusterCands[ci]));
        else if (bestSet) {
          if (ambiguous) {
            anyAmbiguous = !0, totalIgnored += bestSet.length - common.size;
            for (const ci of bestSet) common.has(ci) && kept.push(clusterCands[ci])
          } else kept.push(...bestSet.map(ci => clusterCands[ci]))
        }
      }
      kept.sort((a, b) => a - b);
      if (!p(G, S, kept)) {
        const cur = kept.slice();
        for (;;) {
          const einc = Array.from({ length: m }, () => []);
          cur.forEach((ci, idx) => {
              for (const [eid, sign] of candEdgeSigns[ci])
                einc[eid].push({ idx, sign })
            });
          const gadj = cur.map(() => []);
          for (const list of einc)
            if (2 === list.length) {
            const [a, b] = list, diff = a.sign === b.sign ? 1 : 0;
            gadj[a.idx].push([b.idx, diff]), gadj[b.idx].push([a.idx, diff])
          }
          const odd = findOrientConflict(cur.length, gadj, cur.length);
          if (!odd) break;
          odd.sort((a, b) => {
              const da = S[cur[a]].edgeIds.filter(eid => 1 === einc[eid].length).length,
                db = S[cur[b]].edgeIds.filter(eid => 1 === einc[eid].length).length;
              return da - db || S[cur[b]].cost - S[cur[a]].cost || cur[a] - cur[b]
            });
          cur.splice(odd[0], 1)
        }
        kept.length = 0, kept.push(...cur), anyAmbiguous = !0
      }
      return diag && (diag.searchNodes = (diag.searchNodes || 0) + totalNodes,
        diag.ambiguousSelection = !!(diag.ambiguousSelection || anyAmbiguous),
        diag.selectionSearchComplete = diag.selectionSearchComplete !== !1 && allComplete,
        anyLimited && (diag.searchLimited = !0),
        totalIgnored && (diag.ignoredAmbiguousCells = (diag.ignoredAmbiguousCells || 0) + totalIgnored)),
      kept
    }
    function d(e, t, n = {}, r = null) {
      if (!t.length) return [];
      const budget = Math.max(1e3, n?.maxSearchNodes || Math.max(3e4, 64 * e.edges.length));
      if (!n?._partitioned) {
        const parts = splitOpenComponents(e, t);
        if (parts) {
          const out = [], subBudget = Math.max(1e3, Math.floor(budget / parts.length));
          let nodes = 0, ambiguous = !1, complete = !0, limited = !1, ignored = 0;
          for (const part of parts) {
            if (!part.S.length) continue;
            const cd = {}, closed = f(part.G, part.S,
              { ...n, _partitioned: !0, maxSearchNodes: subBudget },
              cd
            );
            if (closed && !cd.searchLimited)
              out.push(...closed.map(idx => part.candMap[idx])),
            nodes += cd.searchNodes || 0,
            ambiguous ||= !!cd.ambiguousSelection,
            complete &&= !1 !== cd.selectionSearchComplete,
            ignored += cd.ignoredAmbiguousCells || 0;
            else {
              const od = {}, open = solveOpenComponent(part.G, part.S, subBudget, od);
              out.push(...open.map(idx => part.candMap[idx])),
              nodes += (cd.searchNodes || 0) + (od.searchNodes || 0),
              ambiguous ||= !!od.ambiguousSelection,
              complete &&= !1 !== od.selectionSearchComplete,
              limited ||= !!od.searchLimited,
              ignored += od.ignoredAmbiguousCells || 0
            }
          }
          return r && (r.searchNodes = (r.searchNodes || 0) + nodes,
            r.ambiguousSelection = !!(r.ambiguousSelection || ambiguous),
            r.selectionSearchComplete = r.selectionSearchComplete !== !1 && complete,
            limited && (r.searchLimited = !0),
            ignored && (r.ignoredAmbiguousCells = (r.ignoredAmbiguousCells || 0) + ignored)),
          out
        }
      }
      return solveOpenComponent(e, t, budget, r)
    }
    function p(e, t, n) {
      const r = e.edges.map(() => []), vlink = e.nodes.map(() => new Map);
      for (let o = 0; o < n.length; o++)
        for (const s of t[n[o]].loops)
        for (let k = 0; k < s.length; k++) {
        const he = s[k], prev = s[(k + s.length - 1) % s.length], eid = he >> 1, peid = prev >> 1, v =
          e.from(he), list = r[eid];
        if (list.push({ si: o, sign: 1 & he }), list.length > 2)
          return null;
        const m = vlink[v];
        m.has(peid) || m.set(peid, []),
        m.has(eid) || m.set(eid, []),
        m.get(peid).push(eid),
        m.get(eid).push(peid)
      }
      const s = n.map(() => []);
      for (const e of r)
        if (2 === e.length) {
        const [t, n] = e;
        s[t.si].push([n.si, t.sign === n.sign ? 1 : 0]),
        s[n.si].push([t.si, t.sign === n.sign ? 1 : 0])
      }
      const o = new Int8Array(n.length).fill(-1);
      let a = 0;
      for (let e = 0; e < n.length; e++)
        if (o[e] < 0) {
        a++, o[e] = 0;
        const t = [e];
        for (; t.length;) {
          const e = t.pop();
          for (const [n, r] of s[e]) {
            const want = o[e] ^ r;
            if (o[n] < 0) o[n] = want, t.push(n);
            else if (o[n] !== want) return null
          }
        }
      }
      const pinchedVertices = [];
      for (let v = 0; v < vlink.length; v++) {
        const m = vlink[v];
        if (!m.size) continue;
        const seen = new Set;
        let fans = 0;
        for (const eid of m.keys()) {
          if (seen.has(eid)) continue;
          fans++;
          const stack = [eid];
          for (; stack.length;) {
            const cur = stack.pop();
            if (seen.has(cur)) continue;
            seen.add(cur);
            for (const nb of m.get(cur)) seen.has(nb) || stack.push(nb)
          }
        }
        fans > 1 && pinchedVertices.push(v)
      }
      return { flip: o, components: a, pinchedVertices }
    }
    return {
    extractCells: function(m, g = {}) {
      const M = {
        tolerance: 1e-7,
        curveSamples: 16,
        maxCycleVisits: Math.max(1e6, 4096 * m.nodes.length),
        maxCandidates: Math.max(3e4, 128 * m.edges.length),
        maxSearchNodes: Math.max(3e4, 64 * m.edges.length),
        ...g,
        maxSides: 5,
        maxCandidateSides: 5
      }
      ;
      for (const e of [
          "maxSides", "maxCandidateSides", "curveSamples", "maxCycleVisits", "maxCandidates",
          "maxSearchNodes"
        ])
        if (!Number.isInteger(M[e]) || M[e] < 1)
        throw Error("Invalid option " + e)
      ;
      if (!(M.tolerance > 0 && Number.isFinite(M.tolerance)))
        throw Error("Invalid tolerance");
      let b = l(m, M);
      if (!b.edges.length)
        return {
        status: "unresolved",
        fills: [],
        holes: [],
        discarded: [],
        shell: [],
        boundaryEdges: [],
        unusedEdges: [],
        diagnostics: {
      reason: "no-edges", geometricIntersectionCheck: !1 } };
  const v = b.adj.map(e => e.length), y = new Set, x = [];
  for (v.forEach((e, t) => {
        e < 2 && x.push(t) }); x.length;) {
    const e = x.pop();
    for (const t of b.adj[e]) {
      const n = t >> 1;
      if (y.has(n)) continue;
      y.add(n)
          ;
          const r = b.to(t);
          v[e]--, 1 === --v[r] && x.push(r)
        }
      }
      const w = [...y].map(e => b.edges[e].id);
      if (y.size) {
        const e = m.edges.filter((e, t) => !y.has(t)), t = m.nodes.filter((e, t) => v[t] > 0);
        if (!e.length)
          return {
          status: "unresolved",
          fills: [],
          holes: [],
          discarded: [],
        shell: [], boundaryEdges: [], unusedEdges: m.edges.map(e => e.id),
        diagnostics: { reason: "no-cycles", geometricIntersectionCheck: !1 } };
      b = l({ nodes: t, edges: e }, M)
    } else
      v.some(e => 0 === e) && (b = l({ nodes: m.nodes.filter((e, t) => v[t] > 0), edges: m.edges }, M))
      ;
      const S = [], A = new Set,
        k = {
        geometricIntersectionCheck: !1,
        externalShellValidator: "function" == typeof M.acceptShell,
        guarantee: "combinatorial-only",
        maxCandidateSides: M.maxCandidateSides
      };
      let z = !1;
      function q(e, i, l) {
        if (!e.length || e.some(e => e.length < 2) || !i && (1 !== e.length ||
              c(b, e[0]) < 2 || c(b, e[0]) > 5) || e.some(e =>
              !function(e, i) {
              if (2 !== i.length) return !0;
              const l = e.from(i[0]), c = e.to(i[0]), u = e.adj[l].filter(t => e.to(t) === c);
              if (u.length <= 2) return !0
;const h=a(t(e.nodes[c],e.nodes[l])),f=e.nodes[l],d=i.map(e=>e>>1);for(const i of[.25,.5,.75]){const l=[];for(const s of u){
          const c = 1 & s ? e.edges[s >> 1].cp.slice().reverse() : e.edges[s >> 1].cp,
            u = i, d = 1 - u,
            p = f.map((e, t) => d * d * d * c[0][t] + 3 * d * d * u * c[1][t] + 3 * d * u * u * c[2][t] +
              u * u * u * c[3][t]), m = t(p, f), g = t(m, n(h, r(m, h)));
          o(g) > e.eps && l.push({ edge: s >> 1, r: a(g) })
        }
          const c = l.find(e => e.edge === d[0]), p = l.find(e => e.edge === d[1]);
          if (!c || !p) continue;
          const m = e => {
            let t = Math.atan2(r(h, s(c.r, e)), r(c.r, e));
            return t < 0 ? t + 2 * Math.PI : t
        }, g = m(p.r),
          M = l.filter(e => !d.includes(e.edge)).map(e => m(e.r)), b = 1e-7,
          v = g <= Math.PI + b && !M.some(e => e > b && e < g - b),
          y = 2 * Math.PI - g <= Math.PI + b && !M.some(e => e > g + b && e < 2 * Math.PI - b);
        if (!v && !y) return !1
      }
      return !0
    }(b, e)))
  return
        ;
        const u = (e => e.flat().map(e => e >> 1).sort((e, t) => e - t).join(","))(e);
        if (A.has(u)) return;
        if (S.length >= M.maxCandidates) return void (z = !0);
        A.add(u);
        const h = e.flat().map(e => e >> 1);
        if (new Set(h).size !== h.length) return;
        const f = h.length, d = f * f;
        S.push({
        loops: e, planar: i, area: l, sides: f, cost: d, edgeIds: h })
  }
  !function(s, a, l) {
    const { edges: c, adj: u, plane: h, eps: f, from: d, to: p }= s, m = [], g = new Map,
      M = e => {
      const t = e >> 1;
      let n = g.get(t);
      return n || (n = s.samples(2 * t), g.set(t, n)), 1 & e ? n.slice().reverse() : n
      },
        b = e => .5 * e.reduce((t, n, r) => {
          const s = e[(r + 1) % e.length];
          return t + n[0] * s[1] - n[1] * s[0]
        }, 0), v = new Map;
      const origin = c[0].cp[0], axisPlane = [0, 1, 2].some(k =>
          c.every(edge => edge.cp.every(p => p[k] === origin[k])));
for(let e=0;e<u.length;e++){const t=u[e];pairs:for(let n=0;n<t.length;n++)for(let r=n+1;r<t.length;r++){
const s=h([...c[t[n]>>1].cp,...c[t[r]>>1].cp]);if(!s)continue;const firstPlane=m[0];
          if (firstPlane && Math.abs(s.d - firstPlane.d) < f && Math.hypot(s.n[0] - firstPlane.n[0],
              s.n[1] - firstPlane.n[1],
              s.n[2] - firstPlane.n[2]
            ) < 1e-8) {
            firstPlane.seeds.add(e);
            if (axisPlane) break pairs;
            continue;
          }
          // Parallel faces may occupy thousands of distinct planes. Index
          // signed distance as well as direction, then apply the exact tests.
          const o = s.n.map(e => Math.floor(e / 1e-6)),bin=Math.floor(s.d/f);
          let a = null;
          for (let x=-1;x<=1;x++)
            for(let y=-1;y<=1;y++)
              for(let z=-1;z<=1;z++){
                const distances=v.get([o[0]+x,o[1]+y,o[2]+z].join(','));
                if(!distances)continue;
                for(let offset=-1;offset<=1;offset++){
                  const group=distances.get(bin+offset);
                  if(group)for(const p of group)
                    if((!a||p.order<a.order)&&Math.abs(s.d-p.d)<f&&
                       Math.hypot(s.n[0]-p.n[0],s.n[1]-p.n[1],s.n[2]-p.n[2])<1e-8)a=p;
                }
              }
          if (!a) {
            s.order=m.length;s.seeds=new Set();m.push(s);
            const key=o.join(',');
            if(!v.has(key))v.set(key,new Map());
            const distances=v.get(key);
            if(!distances.has(bin))distances.set(bin,[]);
            distances.get(bin).push(s);a=s;
          }
        a.seeds.add(e);
        if (axisPlane) break pairs;
      }
    }
    let y = 0, x = 0;
    for (const s of m) {
          const l = new Set, h = new Set, m = new Map, g = [...s.seeds], v = new Set(g);
          for (; g.length;) {
            const e = g.pop();
            for (const t of u[e]) {
              const e = t >> 1;
              if (h.has(e)) continue;
              if (h.add(e), !c[e].cp.every(e => Math.abs(r(s.n, e) - s.d) <= f))
                continue;
              l.add(e);
              const n = c[e]
;for(const[t,r]of[[n.a,2*e],[n.b,2*e+1]])m.has(t)||m.set(t,[]),m.get(t).push(r),v.has(t)||(v.add(t),g.push(t))}}if(l.size<2)continue;const S=a=>{
          const i = c[a >> 1].cp,
            l = (1 & a ? i.slice().reverse() : i).map(s.project), u = l.slice(1).map(e => t(e, l[0])),
            h = [n(u[0], 3), n(t(u[1], n(u[0], 2)), 3), e(t(u[2], n(u[1], 3)), n(u[0], 3))],
            d = h.findIndex(e => o(e) > f);
          if (d < 0) return { angle: 0, bend: 0 };
          const p = h[d]
          ;
          let m = p.slice(), g = 1;
          for (let t = d + 1; t < h.length; t++) g *= 1e-4, m = e(m, n(h[t], g));
          let M = Math.atan2(p[1], p[0]);
          return Math.abs(M) < 1e-10 ? M = 0 : M < 0 && (M += 2 * Math.PI),
          { angle: M, bend: Math.atan2(p[0] * m[1] - p[1] * m[0], r(p, m)) }
        }, A = new Map
          ;
          for (const e of m.values()) {
            for (const t of e) A.set(t, S(t));
            e.sort((e, t) => {
                const n = A.get(e), r = A.get(t), s = n.angle - r.angle;
                return Math.abs(s) > 1e-9 ? s : n.bend - r.bend || e - t
              })
          }
          const k = new Map([...m].map(([e, t]) => [e, t.length])), z = new Set, q = []
          ;
          for (const [e, t] of k) 1 === t && q.push(e);
          for (; q.length;) {
            const e = q.pop();
            for (const t of m.get(e))
              if (!z.has(t >> 1)) {
              z.add(t >> 1), k.set(e, k.get(e) - 1);
              const n = p(t), r = k.get(n) - 1;
              k.set(n, r), 1 === r && q.push(n)
            }
          }
          for (const [e, t] of m) {
          const n = t.filter(e => !z.has(e >> 1));
          n.length ? m.set(e, n) : m.delete(e)
        }
        const E = new Map;
        let I = 0;
        for (const e of [...m.keys()].sort((e, t) => e - t))
          if (!E.has(e)) {
          const t = [e]
          ;
          for (E.set(e, I); t.length;)
            for (const e of m.get(t.pop()))
            E.has(p(e)) || (E.set(p(e), I), t.push(p(e)));
          I++
        }
        const j = new Array(I).fill(!0);
        for (const [e, t] of m) 2 !== t.length && (j[E.get(e)] = !1);
        const F = new Set, N = []
          ;
          for (const e of [...l].sort((e, t) => e - t))
            for (const t of [2 * e, 2 * e + 1])
            if (!z.has(e) && !F.has(t)) {
            const e = [];
            let n = t;
            for (; !F.has(n);) {
              F.add(n), e.push(n);
              const t = m.get(p(n)), r = t.indexOf(1 ^ n);
              n = t[(r + t.length - 1) % t.length]
            }
          if (n !== t || e.length < 2 || new Set(e.map(e => e >> 1)).size !== e.length)
            continue;
          const r = e.flatMap(e => M(e).slice(0, -1).map(s.project)), o = b(r);
          o > f * f && N.push({ loop: e, poly: r, area: o, component: E.get(d(t)), parent: -1 })
        }
        const simple = N.filter(region => j[region.component]), children = new Map();
        nestPlanarRegions(simple,children,f);
for(const region of N){let depth=0;for(let p=region.parentRegion;p;p=p.parentRegion)depth++;
  if(depth%2)continue;const holes=children.get(region)||[];
  a([region.loop,...holes.map(h=>i(h.loop))],true,region.area-holes.reduce((sum,h)=>sum+h.area,0));y++;x+=holes.length;
}}Object.assign(l,{planes:m.length,
        planarRegions: y, planarHoles: x, planarRule: "even-odd" })
  }(b, q, k);
  let shortcutN = null, shortcutK = null;
  b.plane(b.edges.flatMap(e => e.cp)) || S.length && (shortcutN = f(b, S, M, shortcutK = {})) ?
    (k.cycleVisits = 0, k.cycleSearchComplete = !0, k.planarCycleShortcut = !0) :
    function(e, t, n, s) {
        const { adj: o, to: a, edges: i, plane: l }= e, h = o.map(e => new Set(e.map(a)));
        let f = 0, d = !1;
        for (let m = 0; m < o.length && !d; m++) {
          const g = new Set([m]), M = [], b = new Set;
          function p(s) {
            if (++f > t.maxCycleVisits) d = !0;
            else
              for (const t of o[s]) {
              if (d) return
          ;
          const f = a(t), v = t >> 1;
          if (b.has(v) || f < m) continue;
          if (M.length >= 2 && h[s].has(m) && f !== m) continue;
          if (f === m) {
            if (M.length < 1 || M[0] >= (1 ^ t)) continue;
            const s = [...M, t];
            if (c(e, s) > 5) continue;
            if (u(e, s)) continue;
            const a = l(s.flatMap(e => i[e >> 1].cp));
            if (a) {
          if (s.length <= 5 && s.some(t => o[e.from(t)].filter(
                t => i[t >> 1].cp.every(t => Math.abs(r(a.n, t) - a.d) <= e.eps)
              ).length > 2)) {
            const t = s.flatMap(t => e.samples(t).slice(0, -1).map(a.project)),
              r = Math.abs(t.reduce((e, n, r) => {
                  const s = t[(r + 1) % t.length]
          ;
          return e + n[0] * s[1] - n[1] * s[0]
        }, 0)) / 2;
    r > e.eps * e.eps && n([s], !0, r)
  }
} else n([s], !1, null);
continue
}
if (M.length >= 31 || g.has(f)) continue;
const y = [...M, t];
let x = 1;
for (let t = 1; t < y.length; t++) x += !e.continues(y[t - 1], y[t]);
if (x > 6) continue;
let w = !1
          ;
          for (const e of g) if (e !== s && e !== m && h[f].has(e)) {
            w = !0;
            break }
          w || (g.add(f), b.add(v), M.push(t), p(f), M.pop(), b.delete(v), g.delete(f))
        }
      }
      p(m)
    }
    s.cycleVisits = f, s.cycleSearchComplete = !d
  }(b, M, q, k);
  const E = b.edges.map(() => [])
      ;
      for (const e of S) for (const t of e.edgeIds) E[t].push(e);
      const I = new Map,
        j = S.filter(e => !(e => {
            if (!e.planar || !e.edgeIds.length || e.edgeIds.some(id => E[id].length < 3))
              return !1;
            const n = b.plane(e.edgeIds.flatMap(e => b.edges[e].cp));
            if (!n) return !1;
            const s = new Map, a = e => {
if(s.has(e))return s.get(e);let a=!1,i=!1;if((e=>{if(I.has(e))return I.get(e);const n=e.loops.every(e=>e.every((n,s)=>{
          const a = e[(s + e.length - 1) % e.length], i = b.edges[a >> 1].cp,
            l = b.edges[n >> 1].cp, c = 1 & a ? i.slice().reverse() : i, u = 1 & n ? l.slice().reverse() : l,
            h = t(c[3], c[2]), f = t(u[1], u[0]), d = o(h), p = o(f);
          return d > b.eps && p > b.eps && r(h, f) >= (1 - 1e-7) * d * p
        }));
    return I.set(e, n),
          n
        })(e))
      return s.set(e, 0), 0;
    for (const t of e.edgeIds)
      for (const e of b.edges[t].cp) {
      const t = r(n.n, e) - n.d;
      a ||= t > b.eps, i ||= t < -b.eps }
    const l = a && !i ? 1 : i && !a ? -1 : 0;
    return s.set(e, l), l
  };
  return e.edgeIds.every(t => {
      let n = !1, r = !1
          ;
          for (const s of E[t]) if (s !== e) {
            const e = a(s);
            n ||= 1 === e, r ||= -1 === e }
          return n && r
        })
    })(e));
k.internalPlanarPartitionsSkipped = S.length - j.length,
j.length !== S.length && (S.length = 0, S.push(...j)),
k.candidates = S.length,
k.candidateCapReached = z
      ;
      const F = frameValueKey([
          b.edges.map(e => [e.id, e.a, e.b, e.boundary]),
          S.map(e => [e.loops, e.planar, e.cost]),
          M.maxSides
        ]);
      if (M.previous?._selectionKey === F)
        return {
        ...M.previous, diagnostics: { ...M.previous.diagnostics, selectionReused: !0,
      searchNodes: 0 } };
  let N = shortcutN && !k.internalPlanarPartitionsSkipped ?
    (Object.assign(k, shortcutK), shortcutN) : f(b, S, M, k), O = !!N && !k.ambiguousSelection,
    P = N ? h(b, S, N) || p(b, S, N) : null;
  N || (N = d(b, S, M, k), P = p(b, S, N), k.partial = !0);
  const T = N.map((e, t) => {
      const n = S[e], r = 1 === P?.flip[t];
      return {
        id: e,
        planar: n.planar,
        sides: n.sides,
        area: n.area,
        loops: n.loops.map(e => (r ? i(e) : e).map(e => ({ edge: b.edges[e >> 1].id, reversed: !!(1 & e) }))),
        _edges: n.edgeIds }
    }), C = T, V = new Map;
  C.forEach((e, t) => e._edges.forEach(e => {
        V.has(e) || V.set(e, []), V.get(e).push(t) }));
  const D = C.map(() => [])
      ;
      for (const [e, t] of V)
        if (!b.edges[e].boundary)
        for (const e of t) for (const n of t) e !== n && D[e].push(n);
      const B = new Set, R = [];
      for (let e = 0; e < C.length; e++)
        if (!B.has(e)) {
        const t = [], n = [e];
        for (B.add(e); n.length;) {
          const e = n.pop();
          t.push(e)
          ;
          for (const t of D[e]) B.has(t) || (B.add(t), n.push(t))
        }
        R.push(t)
      }
      const L = new Set(C.map((e, t) => t)), H = C.map(() => []);
      for (const e of V.values())
        for (const t of e) for (const n of e) t !== n && H[t].push(n);
      const U = new Int32Array(C.length).fill(-1);
      let Z = 0
      ;
      for (let e = 0; e < C.length; e++)
        if (U[e] < 0) {
        const t = [e];
        for (U[e] = Z; t.length;) {
          const e = t.pop();
          for (const n of H[e]) U[n] < 0 && (U[n] = Z, t.push(n))
        }
        Z++
      }
      for (let e = 0; e < Z; e++) {
        const t = R.filter(t => U[t[0]] === e);
        if (t.length < 2) continue
        ;
        t.sort((e, t) => t.length - e.length);
        const n = t[0].length > t[1].length ? t[0] : [], r = new Set(n);
        for (const e of t) for (const t of e) r.has(t) || L.delete(t)
      }
      const $ = C.filter((e, t) => L.has(t)), Q = C.filter((e, t) => !L.has(t)), K = new Map
      ;
      $.forEach(e => e._edges.forEach(e => K.set(e, (K.get(e) ?? 0) + 1)));
      const Y = b.edges.filter((e, t) => e.boundary && 2 === (K.get(t) ?? 0)).map(e => e.id);
      k.unresolvedBoundary = Y,
      k.eulerCharacteristic = O ? b.nodes.length - b.edges.length + T.reduce(
        (e, t) => e + 2 - t.loops.length,
        0
      ) : null,
      k.components = P?.components ?? R.length,
      k.pinchedVertices = P?.pinchedVertices?.length || 0,
      k.vertexManifold = 0 === k.pinchedVertices,
      k.genus = O && k.vertexManifold ? (2 * k.components - k.eulerCharacteristic) / 2 : null;
      const X = e => {
        const { _edges: t, ...n }= e;
        return n
      };
      return {
        _selectionKey: F,
        sourceClosed: O,
      status: !O || Q.length || Y.length ? $.length ? "surface-open" : "unresolved" : "closed-candidate",
      fills: $.map(X), holes: [], discarded: Q.map(X), shell: T.map(X),
      boundaryEdges: b.edges.filter((e, t) => 1 === K.get(t)).map(e => e.id),
unusedEdges:[...w,...b.edges.filter((e,t)=>!K.has(t)).map(e=>e.id)],diagnostics:k}}}}
  const o = (a, b) => [a[0]-b[0], a[1]-b[1], a[2]-b[2]];
  const a = (v, s) => [v[0]*s, v[1]*s, v[2]*s];
  const i = (x, y) => x[0]*y[0] + x[1]*y[1] + x[2]*y[2];
  const l = (x, y) => [x[1]*y[2]-x[2]*y[1], x[2]*y[0]-x[0]*y[2], x[0]*y[1]-x[1]*y[0]];
  const c = v => Math.hypot(v[0], v[1], v[2]);
  const { extractCells: r } = h();
function translatedRingCells(data){
 const sequences=data.sequences;
 if(!sequences||sequences.length<1000)return null;
 const rails=new Map(),upper=new Map(),rings=[],seen=new Set(),points=[];
 let delta=null,baseCount=0,topCount=0;
 for(const q of sequences){
   if(q.closed)continue;
   if(q.segments.length!==1)return null;
   const e=data.segments[q.segments[0]];
   if(!e||rails.has(e.a)||upper.has(e.b)||e.boundary||e.ha?.some(Boolean)||e.hb?.some(Boolean))return null;
   const a=data.vertices[e.a],b=data.vertices[e.b];
   if(!a||!b)return null;
   delta??=M(b,a);
   if(!b.every((v,k)=>Math.abs(v-a[k]-delta[k])<=32*Number.EPSILON*Math.max(1,Math.abs(v),Math.abs(a[k]))))return null;
   rails.set(e.a,e);upper.set(e.b,e);seen.add(e.id);
 }
 if(!delta||rails.size*2!==Object.keys(data.vertices).length||seen.size!==rails.size)return null;
 const top=new Map();
 for(const q of sequences){
   if(!q.closed)continue;
   if(q.segments.length<3)return null;
   const bottom=rails.has(q.first);
   let at=q.first;
   for(const id of q.segments){
     const e=data.segments[id];
     if(!e||e.id!==id||e.a!==at||seen.has(id)||e.boundary||!e.ha||!e.hb)return null;
     if(bottom){
       if(!rails.has(at)||upper.has(at))return null;
       points.push(...P(data,e));baseCount++;
     }else{
       if(!upper.has(at)||rails.has(at)||top.has(at))return null;
       top.set(at,e);topCount++;
     }
     seen.add(id);at=e.b;
   }
   if(at!==q.first)return null;
   if(bottom)rings.push(q);
 }
 if(baseCount!==rails.size||topCount!==baseCount||seen.size!==Object.keys(data.segments).length)return null;
 const plane=ne(points);
 if(!plane?.planar||Math.abs(v(plane.normal,delta))<1e-8||plane.maxError>1e-9)return null;
 const regions=[],children=new Map(),mapped=new Set(),fills=[];
 const hardEdges=Math.abs(v(plane.normal,w(delta)))>1-1e-12?[]:null;
 const ref=(edge,reversed=false)=>({edge:edge.id,reversed});
 const reverse=loop=>loop.slice().reverse().map(r=>({edge:r.edge,reversed:!r.reversed}));
 const face=(loops,planar,area)=>fills.push({id:fills.length,planar,sides:loops[0].length,area,loops});
 let scale=0;
 for(const q of rings){
   const poly=[],bottom=[],lid=[],walls=[];
   for(const id of q.segments){
     const e=data.segments[id],a=rails.get(e.a),b=rails.get(e.b),t=top.get(a.b);
     if(!t||t.b!==b.b||mapped.has(t.id)||!e.ha.every((x,k)=>x===t.ha[k])||!e.hb.every((x,k)=>x===t.hb[k]))return null;
     mapped.add(t.id);
     const cp=P(data,e),chord=M(cp[3],cp[0]);
     if(hardEdges){
       // Cap seams are perpendicular. The two transverse tangents are
       // constant along a straight rail, so one comparison is exact.
       hardEdges.push(e.id,t.id);
       const prev=data.segments[q.segments[(bottom.length+q.segments.length-1)%q.segments.length]];
       const before=w(n.SurfacePatch.tangentVector(P(data,prev),1)),after=w(n.SurfacePatch.tangentVector(cp,0));
       if(v(before,after)<=0||x(y(before,after))>1e-4)hardEdges.push(a.id);
     }
     if(A(cp[0],cp[3])<=1e-9)return null;
     const flat=[e.ha,e.hb].every(h=>x(y(chord,h))<=1e-10*x(chord));
     const samples=Z(data,id);
     for(let i=0;i+1<samples.length;i++){
       const rel=M(samples[i].position,plane.origin),u=v(rel,plane.u),w=v(rel,plane.v);
       scale=Math.max(scale,Math.abs(u),Math.abs(w));poly.push([u,w]);
     }
     bottom.push(ref(e));lid.push(ref(t));
     walls.push({flat,loop:[ref(e),ref(b),ref(t,true),ref(a,true)]});
   }
   let twice=0;
   for(let j=1;j+1<poly.length;j++){
     const a=poly[0],b=poly[j],c=poly[j+1];
     twice+=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
   }
   if(!(Math.abs(twice)>1e-14))return null;
   if(twice<0)poly.reverse();
   regions.push({component:regions.length,poly,area:Math.abs(twice)/2,bottom,lid,walls,flip:twice*v(plane.normal,delta)<0});
 }
 nestPlanarRegions(regions,children,scale*2e-7);
 let components=0,genus=0;
 for(const r of regions){
   let inside=false;
   for(let p=r.parentRegion;p;p=p.parentRegion)inside=!inside;
   if(inside)continue;
   const base=[],lid=[],holes=children.get(r)||[];
   components++;genus+=holes.length;
   for(const part of [r,...holes]){
     const flip=part.flip!==(r!==part);
     for(const w of part.walls)face([flip?reverse(w.loop):w.loop],w.flat);
     base.push(flip?part.bottom:reverse(part.bottom));lid.push(flip?reverse(part.lid):part.lid);
   }
   const area=holes.reduce((a,h)=>a-h.area,r.area);
   face(base,true,area);face(lid,true,area);
 }
 return {sourceClosed:true,status:'closed-candidate',fills,shell:fills,holes:[],discarded:[],boundaryEdges:[],unusedEdges:[],
   ringHardEdges:hardEdges,
   diagnostics:{translatedRings:true,components,genus,eulerCharacteristic:2*(components-genus),vertexManifold:true,
     cycleSearchComplete:true,selectionSearchComplete:true,candidateCapReached:false,ambiguousSelection:false,
     unresolvedBoundary:[],pinchedVertices:0,planarRule:'even-odd',supportedSides:[2,3,4,5],planarSideLimit:null}};
}
function resolvePinchedFans(data,input,result){
  const diagnostics=result.diagnostics;
  if(result.sourceClosed||!result.boundaryEdges?.length||!diagnostics.cycleSearchComplete||
     !diagnostics.selectionSearchComplete||diagnostics.candidateCapReached||diagnostics.planes<=1)return result;
  let triangles=0;
  for(const face of result.shell)if(face.planar&&face.sides===3&&++triangles===6)break;
  if(triangles<6)return result;
  const incident=new Map();
  for(const edge of input.edges)for(const v of [edge.a,edge.b]){
    if(!incident.has(v))incident.set(v,[]);incident.get(v).push(edge.id);
  }
  const stars=new Map();
  for(const [id,edges] of incident)if(edges.length>=6&&edges.length%2===0)stars.set(id,new Map(edges.map(edge=>[edge,[]])));
  if(!stars.size)return result;
  const origin=ref=>data.segments[ref.edge][ref.reversed?'b':'a'],open=new Set(result.boundaryEdges),exposed=new Set();
  for(const face of result.shell)for(const loop of face.loops)for(let k=0;k<loop.length;k++){
    const id=origin(loop[k]),star=stars.get(id);if(!star)continue;
    const rim=loop[(k+1)%loop.length].edge;
    if(face.loops.length!==1||loop.length!==3||!face.planar||open.has(rim)&&data.segments[rim].boundary){stars.delete(id);continue;}
    if(open.has(rim))exposed.add(id);
    star.get(loop[k].edge).push(origin(loop[(k+2)%3]));
    star.get(loop[(k+2)%3].edge).push(origin(loop[(k+1)%3]));
  }
  const sectors=new Map(),nodes=input.nodes.slice(),neighbors=new Map();
  for(const [id,star] of stars){
    if(!exposed.has(id))continue;
    const p=data.vertices[id],link=new Map(),witnesses=[];
    for(const [sid,opposite] of star){
      const edge=data.segments[sid],other=edge.a===id?edge.b:edge.a;
      if(opposite.length!==2||!rt(p,data.vertices[other],edge.a===id?edge.ha:edge.hb,edge.a===id?edge.hb:edge.ha))break;
      link.set(other,opposite);
      const axis=o(data.vertices[other],p),normals=opposite.map(v=>l(axis,o(data.vertices[v],p))),[n0,n1]=normals;
      if(i(n0,n1)<0&&c(l(n0,n1))<=1e-9*c(n0)*c(n1))witnesses.push(other);
    }
    if(link.size!==star.size||!witnesses.length)continue;
    // Each triangular sector joins one spoke from each of the two links.
    // Walk this ring once; all available planar witnesses must agree.
    const diagonals=new Set(),visited=new Set();let previous=null,current=witnesses[0];
    while(link.has(current)&&!visited.has(current)){
      if(visited.size%2===0)diagonals.add(current);
      visited.add(current);const next=link.get(current).find(v=>v!==previous);
      previous=current;current=next;
    }
    if(current!==witnesses[0]||visited.size!==star.size||witnesses.some(v=>!diagonals.has(v)))continue;
    const virtual=Symbol();nodes.push({id:virtual,p});neighbors.set(id,visited);
    sectors.set(id,{virtual,diagonals});
  }
  if(!sectors.size)return result;
  const endpoint=(id,other)=>sectors.get(id)?.diagonals.has(other)?sectors.get(id).virtual:id;
  const recovered=r({nodes,edges:input.edges.map(edge=>({...edge,a:endpoint(edge.a,edge.b),b:endpoint(edge.b,edge.a)}))});
  if(!recovered.diagnostics.vertexManifold||recovered.diagnostics.ambiguousSelection||
     !recovered.diagnostics.selectionSearchComplete || !recovered.diagnostics.cycleSearchComplete ||
       recovered.diagnostics.candidateCapReached)
     return result;
  if(!recovered.sourceClosed){
    // Other components of this cage may be intentionally open. Certify both
    // directed uses of every affected edge before replacing their local cells.
    const uses=new Map();
    for(const face of recovered.shell)for(const loop of face.loops)for(const ref of loop){
      const counts=uses.get(ref.edge)||[0,0];counts[Number(ref.reversed)]++;uses.set(ref.edge,counts);
    }
    const visited=new Set(sectors.keys()),pending=[...visited];
    while(pending.length){
      const vertex=pending.pop();
      for(const id of incident.get(vertex)){
        const counts=uses.get(id);if(counts?.[0]!==1||counts[1]!==1)return result;
        const edge=data.segments[id],other=edge.a===vertex?edge.b:edge.a;
        if(!visited.has(other)){visited.add(other);pending.push(other);}
      }
    }
  }
  // The shell, filled and discarded cells share their loops. Pick the opposite
  // tessellation diagonal when the default one would reuse a cage edge.
  for(const face of recovered.shell){
    const loop=face.loops[0];if(!face.planar||face.loops.length!==1||loop.length!==4)continue;
    const a=origin(loop[0]),b=origin(loop[2]);
    if(neighbors.get(a)?.has(b)||neighbors.get(b)?.has(a))loop.push(loop.shift());
  }
  recovered.diagnostics.pinchedVertices=sectors.size;recovered.diagnostics.vertexManifold=false;
  if(recovered.diagnostics.eulerCharacteristic!==null)recovered.diagnostics.eulerCharacteristic-=sectors.size;
  recovered.diagnostics.genus=null;
  return recovered;
}
function resolveCage(data,previous){
  const rings=translatedRingCells(data);
  if(rings)return rings;
  const nodes = Object.entries(data.vertices || {}).filter(([, p]) =>
      Array.isArray(p) && p.length === 3 && p.every(Number.isFinite)).map(
    ([id, p]) => ({ id, p: p.slice() })
  );
  const index=new Map(nodes.map((v,i)=>[v.id,i])),edges=[],pairs=new Map(),parallel=new Map(),duplicates=[];
  for(const edge of Object.values(data.segments||{})){
    const aIndex=index.get(edge.a),bIndex=index.get(edge.b);
    if(aIndex===undefined||bIndex===undefined||aIndex===bIndex||c(o(nodes[aIndex].p,nodes[bIndex].p))<=1e-9||
       ![edge.ha,edge.hb].every(h=>!h||h.length===3&&h.every(Number.isFinite)))continue;
    const pair=Math.min(aIndex,bIndex)*nodes.length+Math.max(aIndex,bIndex),first=pairs.get(pair);
    const row={id:edge.id,a:edge.a,b:edge.b,boundary:!!edge.boundary,ta:a(edge.ha||[0,0,0],3),tb:a(edge.hb||[0,0,0],-3)};
    if(first){
      let loci=parallel.get(pair);
      if(!loci){loci=new Map([[splineSpanKey(data,data.segments[first.id]),first]]);parallel.set(pair,loci);}
      const key=splineSpanKey(data,edge),existing=loci.get(key);
      if(existing){existing.boundary||=!!edge.boundary;duplicates.push(edge.id);continue;}
      loci.set(key,row);
    }else pairs.set(pair,row);
    edges.push(row);
  }
  if (!edges.length)
    return {
    status: 'unresolved',
    fills: [],
    holes: [],
    shell: [],
    discarded: [],
    boundaryEdges: [],
    unusedEdges: [],
    diagnostics: { reason: 'no-edges', supportedSides: [2, 3, 4, 5] }
  };
  const input={nodes,edges},reuse=duplicates.length||previous?.diagnostics?.coincidentSpans?null:previous;
  const result=resolvePinchedFans(data,input,r(input,{previous:reuse}));
  if(duplicates.length){result.unusedEdges=result.unusedEdges.concat(duplicates);result.diagnostics.coincidentSpans=duplicates.length;}
  result.diagnostics.supportedSides=[2,3,4,5];result.diagnostics.planarRule='even-odd';result.diagnostics.planarSideLimit=null;
  return result;
}
  return { resolve: resolveCage, translatedRingCells, createFrameCageCells: h, nestPlanarRegions, fitPlane: ne, isStraight: rt, splineSpanKey };
}

export function resolveReferenceCage(data, previous = null, wasmCore = null) {
  return createCageResolverOracle({ wasmCore }).resolve(data, previous);
}
export function resolveReferenceTranslatedRingCells(data, wasmCore = null) {
  return createCageResolverOracle({ wasmCore }).translatedRingCells(data);
}

// Verbatim frozen JS reference oracle extracted from index.html (commit b5a9056)
// before moving FrameCubicFit (X) and FrameOutline (G) into shared C++23.
// Used solely by tests to verify bit-exact parity of the C++23 module.

export function createSplineOutlineOracle() {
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
})();
  return { FrameCubicFit: X, FrameOutline: G };
}

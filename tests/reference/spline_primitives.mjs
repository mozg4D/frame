// Verbatim frozen JS reference oracle extracted from index.html (commit 2e02964)
// before moving spline profile primitives (square, circle, polyhedron, helix, gear, pulley) into shared C++23.
// Used solely by tests to verify bit-exact parity of the C++23 module.

const l = (x, lo, hi) => Math.max(lo, Math.min(hi, x));
const ge = Object.freeze({});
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
function fitPulleyFlank(points,startTangent,endTangent){
  const start=points[0],end=points.at(-1),lengths=[0];
  for(let i=1;i<points.length;i++)lengths.push(lengths[i-1]+Math.hypot(points[i][0]-points[i-1][0],points[i][1]-points[i-1][1]));
  const total=lengths.at(-1),chord=Math.hypot(end[0]-start[0],end[1]-start[1]);
  if(total<=1e-9)return [start,start,end,end];
  let parameters=lengths.map(length=>length/total),best=null,bestError=Infinity;
  for(let iteration=0;iteration<6;iteration++){
    let aa=0,ab=0,bb=0,ar=0,br=0;
    for(let i=0;i<points.length;i++){
      const t=parameters[i],s=1-t,u=3*s*s*t,v=3*s*t*t;
      for(let k=0;k<2;k++){
        const a=u*startTangent[k],b=-v*endTangent[k];
        const residual=points[i][k]-(s*s*s+u)*start[k]-(v+t*t*t)*end[k];
        aa+=a*a;ab+=a*b;bb+=b*b;ar+=a*residual;br+=b*residual;
      }
    }
    const det=aa*bb-ab*ab,minimum=Math.max(1e-9,1e-6*chord);
    let a=chord/3,b=chord/3;
    if(Math.abs(det)>1e-12){a=(ar*bb-br*ab)/det;b=(aa*br-ab*ar)/det;}
    if(a<minimum||b<minimum||a>2*total||b>2*total)a=b=chord/3;
    const curve=[start,start.map((x,k)=>x+a*startTangent[k]),end.map((x,k)=>x-b*endTangent[k]),end];
    const next=[0];let error=0,monotone=true;
    for(let i=1;i+1<points.length;i++){
      const t=parameters[i],{p,d,dd}=X.jet(curve,t),dx=p[0]-points[i][0],dy=p[1]-points[i][1];
      error=Math.max(error,dx*dx+dy*dy);
      const denominator=d[0]*d[0]+d[1]*d[1]+dx*dd[0]+dy*dd[1];
      const value=Math.abs(denominator)>1e-12?t-(dx*d[0]+dy*d[1])/denominator:t;
      const candidate=Math.max(0,Math.min(1,value));
      if(candidate<=next.at(-1)+1e-7)monotone=false;
      next.push(candidate);
    }
    if(error<bestError){best=curve;bestError=error;}
    if(!monotone)break;
    parameters=[...next,1];
  }
  return best;
}
const X = (() => {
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
  return { jet };
})();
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
  const fe = 2 * Math.PI, de = Math.PI / 180;
  function pe(e) {
    let t = Number.isFinite(+e?.approximation) ?
      +e.approximation : Number.isFinite(+e?.subdivs) ? 360 / Math.max(3, +e.subdivs) : 10;
    return l(Math.round(t), 1, 180)
  }
  function $e(e, t, n = null) {
    let r = N(e, !0), s = t.map(t => F(e, t))
    ;
    for (let t = 0; t < s.length; t++) {
      let o = n?.[t] || [[0, 0, 0], [0, 0, 0]], a = O(e, r, s[t], s[(t + 1) % s.length], o[0], o[1]);
      n && (e.segments[a].soft = !0)
    }
    return r
  }
  function Ge(e, t) {
    if (!t.length) return null;
    const n = N(e, !0), r = F(e, t[0][0]), s = [r];
    let o = r;
    for (let a = 0; a < t.length; a++) {
      const i = t[a], l = a === t.length - 1 ? r : F(e, i[3]),
        c = O(e, n, o, l,
        [i[1][0] - i[0][0], i[1][1] - i[0][1], (i[1][2] || 0) - (i[0][2] || 0)],
        [i[2][0] - i[3][0], i[2][1] - i[3][1], (i[2][2] || 0) - (i[3][2] || 0)]
      );
      i.soft && (e.segments[c].soft = !0), o = l, s.push(l)
    }
    return n
  }
  function _e(e, t, n) {
    const r = n - t, s = 4 / 3 * Math.tan(r / 4) * e, o = Math.cos(t), a = Math.sin(t),
      i = Math.cos(n), l = Math.sin(n), c = [e * o, e * a, 0], u = [e * i, e * l, 0];
    return Object.assign([c, [c[0] - a * s, c[1] + o * s, 0], [u[0] + l * s, u[1] - i * s, 0], u],
      { soft: !0 }
    )
  }
  function We(e, t) {
    const n = .5 * Math.max(0, +t || 0);
    if (n <= 1e-9) return null;
    const r = [];
    for (let e = 0; e < 4; e++) r.push(_e(n, e * Math.PI / 2, (e + 1) * Math.PI / 2));
    return Ge(e, r)
  }
  const Je = Object.freeze({
      GT2: {
        pitch: 2,
        pld: .254,
  points: [
    [-.747183, 0], [-.648009, .037218], [-.598311, .130528], [-.578605, .238423], [-.547291, .343077],
    [-.504797, .443762], [-.451556, .53975], [-.358229, .636924], [-.2484, .707276], [-.127259, .750044],
    [0, .76447], [.127259, .750044], [.2484, .707276], [.358229, .636924], [.451556, .53975],
    [.504649, .443762], [.547158, .343077], [.578556, .238423], [.598311, .130528], [.647876, .037218],
    [.747183, 0]
  ]
},GT3:{pitch:3,pld:.381,
  points: [
    [-1.155171, 0], [-1.065317, .016448], [-.989057, .062001], [-.93297, .130969], [-.90364, .217664],
    [-.863705, .408181], [-.800056, .591388], [-.713587, .765004], [-.60519, .926747],
    [-.469751, 1.032548], [-.320719, 1.108119], [-.162625, 1.153462], [0, 1.168577], [.162625, 1.153462],
    [.320719, 1.108119], [.469751, 1.032548], [.60519, .926747], [.713587, .765004], [.800056, .591388],
    [.863705, .408181], [.90364, .217664], [.932921, .130969], [.988924, .062001], [1.065168, .016448],
    [1.155171, 0]
  ]
},GT5:{pitch:5,pld:.5715,
  points: [
    [-1.975908, 0], [-1.797959, .03212], [-1.646634, .121224], [-1.534534, .256431], [-1.474258, .426861],
    [-1.446911, .570808], [-1.411774, .712722], [-1.368964, .852287], [-1.318597, .989189],
    [-1.260788, 1.123115], [-1.195654, 1.25375], [-1.12331, 1.380781], [-1.043869, 1.503892],
    [-.935264, 1.612278], [-.817959, 1.706414], [-.693181, 1.786237], [-.562151, 1.851687],
    [-.426095, 1.9027], [-.286235, 1.939214], [-.143795, 1.961168], [0, 1.9685], [.143796, 1.961168],
    [.286235, 1.939214], [.426095, 1.9027], [.562151, 1.851687], [.693181, 1.786237], [.817959, 1.706414],
    [.935263, 1.612278], [1.043869, 1.503892], [1.123207, 1.380781], [1.195509, 1.25375],
    [1.26065, 1.123115], [1.318507, .989189], [1.368956, .852287], [1.411872, .712722],
    [1.447132, .570808], [1.474611, .426861], [1.534583, .256431], [1.646678, .121223],
    [1.798064, .03212], [1.975908, 0]
  ]
},H3M:{pitch:3,pld:.381,
  points: [
    [-1.135062, 0], [-1.048323, .015484], [-.974284, .058517], [-.919162, .123974], [-.889176, .206728],
    [-.81721, .579614], [-.800806, .653232], [-.778384, .72416], [-.750244, .792137], [-.716685, .856903],
    [-.678005, .918199], [-.634505, .975764], [-.586483, 1.029338], [-.534238, 1.078662],
    [-.47807, 1.123476], [-.418278, 1.16352], [-.355162, 1.198533], [-.289019, 1.228257],
    [-.22015, 1.25243], [-.148854, 1.270793], [-.07543, 1.283087], [-176e-6, 1.28905],
    [.075081, 1.283145], [.148515, 1.270895], [.219827, 1.252561], [.288716, 1.228406],
    [.354879, 1.19869], [.418018, 1.163675], [.477831, 1.123623], [.534017, 1.078795],
    [.586276, 1.029452], [.634307, .975857], [.677809, .91827], [.716481, .856953], [.750022, .792167],
    [.778133, .724174], [.800511, .653236], [.816857, .579614], [.888471, .206728], [.919014, .123974],
    [.974328, .058517], [1.048362, .015484], [1.135062, 0]
  ]
},H5M:{pitch:5,pld:.5715,
  points: [
    [-1.89036, 0], [-1.741168, .02669], [-1.61387, .100806], [-1.518984, .21342], [-1.467026, .3556],
    [-1.427162, .960967], [-1.398568, 1.089602], [-1.359437, 1.213531], [-1.310296, 1.332296],
    [-1.251672, 1.445441], [-1.184092, 1.552509], [-1.108081, 1.653042], [-1.024167, 1.746585],
    [-.932877, 1.832681], [-.834736, 1.910872], [-.730271, 1.980701], [-.62001, 2.041713],
    [-.504478, 2.09345], [-.384202, 2.135455], [-.259708, 2.167271], [-.131524, 2.188443],
    [-176e-6, 2.198511], [.131296, 2.188504], [.259588, 2.167387], [.384174, 2.135616],
    [.504527, 2.093648], [.620123, 2.04194], [.730433, 1.980949], [.834934, 1.911132],
    [.933097, 1.832945], [1.024398, 1.746846], [1.108311, 1.653291], [1.184308, 1.552736],
    [1.251865, 1.445639], [1.310455, 1.332457], [1.359552, 1.213647], [1.39863, 1.089664],
    [1.427162, .960967], [1.467026, .3556], [1.518984, .21342], [1.61387, .100806], [1.741168, .02669],
    [1.89036, 0]
  ]
} });
function cachedText(n) { return n; }
function et(e, t) {
let n = E({ angle: pe(t) });
if ("square" === e) {
let e = .5 * Math.max(0, +t.w || 0), r = .5 * Math.max(0, +t.h || 0);
$e(n, [[-e, -r, 0], [e, -r, 0], [e, r, 0], [-e, r, 0]])
} else if ("circle" === e) {
      let e = .5 * Math.max(0, +t.diameter || 0), r = .5522847498307936 * e, s = [[0, r, 0], [-r, 0, 0],
        [0, -r, 0], [r, 0, 0]
      ];
      $e(n, [[e, 0, 0], [0, e, 0], [-e, 0, 0], [0, -e, 0]],
        s.map((e, t) => [e, s[(t + 1) % 4].map(e => -e)])
      )
    } else if ("polyhedron" === e) {
      let e = Math.max(3, Math.round(+t.faces || 3)), r = .5 * Math.max(0, +t.diameter || 0), s = [];
      for (let t = 0; t < e; t++) {
        let n = .5 * Math.PI - t / e * fe;
        s.push([Math.cos(n) * r, Math.sin(n) * r, 0])
      }
      $e(n, s)
    } else
      "helix" === e ? function(e, t) {
      const n = Math.max(0, +t.startDiameter || 0), r = Math.max(0, +t.endDiameter || 0),
        s = Math.max(.001, +t.turns || 0), o = Math.max(0, +t.pitch || 0), a = fe * s,
        i = Math.max(1, Math.ceil(4 * s)), l = N(e, !1), c = [];
      for (let t = 0; t <= i; t++) {
const l=t/i,u=a*l,h=.5*(n+(r-n)*l),f=(l-.5)*o*s;c.push(F(e,[h*Math.cos(u),h*Math.sin(u),f]))}const u=.5*(r-n)/a,h=o/fe;for(let t=0;t<i;t++){
        const s = a * t / i, o = a * (t + 1) / i, f = o - s, d = .5 * (n + t / i * (r - n)),
          p = .5 * (n + (t + 1) / i * (r - n)), m = 4 / 3 * Math.tan(f / 4), g = Math.cos(s),
          M = Math.sin(s), b = Math.cos(o), v = Math.sin(o),
          y = [(u * g - d * M) * m, (u * M + d * g) * m, h * f / 3],
          x = [-(u * b - p * v) * m, -(u * v + p * b) * m, -h * f / 3],
          w = O(e, l, c[t], c[t + 1], y, x)
;e.segments[w].soft=!0}}(n,t):"gear"===e?function(e,t){
      const n = Math.max(4, Math.round(+t.teeth || 20)), r = Math.max(1e-12, +t.module || 2),
        s = 20 * Math.PI / 180, o = fe / n, a = r * n * .5, i = a * Math.cos(s),
        l = a + r, c = Math.max(.05 * r, a - 1.25 * r),
        rootT = Math.sqrt(Math.max(0, (c / i) ** 2 - 1)), u = Math.tan(s) - s,
        h = Math.PI / (2 * n), f = Math.sqrt(Math.max(0, (l / i) ** 2 - 1)), d = [],
        p = (e, t) => {
        const n = Math.cos(t), r = Math.sin(t);
        return [e[0] * n - e[1] * r, e[0] * r + e[1] * n, 0]
      },
        m = (e, t, n) => {
        const r = [i * (Math.cos(e) + e * Math.sin(e)), i * (Math.sin(e) - e * Math.cos(e))], s =
          p(r, -h - u), o = t < 0 ? s : [s[0], -s[1], 0];
        return p(o, n)
      }, g = (side, rotation) => {
  const curves=[],derivative=t=>{const v=p([i*t*Math.cos(t),i*t*Math.sin(t)],-h-u);return p(side<0?v:[v[0],-v[1]],rotation);};
  const fit = (ta, tb, depth = 0) => {
    const a = m(ta, side, rotation), b = m(tb, side, rotation), da = derivative(ta),
      db = derivative(tb), step = (tb - ta) / 3,
      cp = [a, a.map((v, k) => v + da[k] * step), b.map((v, k) => v - db[k] * step), b],
      error = Math.max(...[.125, .25, .5, .75, .875].map(u =>
          Math.hypot(...oePoint(cp, u).map((x, k) => x - m(ta + (tb - ta) * u, side, rotation)[k]))));
    if (error > r * .008 && depth < 10) {
      const mid = (ta + tb) / 2;
      fit(ta, mid, depth + 1);
      fit(mid, tb, depth + 1);
    } else curves.push(Object.assign(cp, { soft: true }));
  };
  const oePoint = (c, t) => c[0].map((_, k) => (1 - t) ** 3 * c[0][k] + 3 * (1 - t) ** 2 * t * c[1][k] +
      3 * (1 - t) * t * t * c[2][k] + t ** 3 * c[3][k]);
  const pitchT = Math.tan(s);
  if (rootT < pitchT && pitchT < f) {
    fit(rootT, pitchT);
    fit(pitchT, f);
  } else fit(rootT, f);
  return curves;
};for(let e=0;e<n;e++){
        const t = e * o, n = m(rootT, -1, t), r = m(f, -1, t), s = m(f, 1, t),
          a = m(rootT, 1, t), i = Math.atan2(n[1], n[0]), u = Math.atan2(a[1], a[0]),
          h = [c * Math.cos(i), c * Math.sin(i), 0], p = [c * Math.cos(u), c * Math.sin(u), 0];
        Math.hypot(h[0] - n[0], h[1] - n[1]) > 1e-9 && d.push([h, h, n, n]), d.push(...g(-1, t))
        ;
        let M = Math.atan2(r[1], r[0]), b = Math.atan2(s[1], s[0]);
        for (; b < M;) b += fe;
        d.push(_e(l, M, b));
        const v = g(1, t);
        for (const e of v.reverse())
          d.push(Object.assign([e[3], e[2], e[1], e[0]], { soft: !0 }));
        Math.hypot(a[0] - p[0], a[1] - p[1]) > 1e-9 && d.push([a, a, p, p])
        ;
        let y = m(rootT, -1, t + o), x = Math.atan2(y[1], y[0]), w = Math.atan2(p[1], p[0]);
        for (; x < w;) x += fe;
        d.push(_e(c, w, x))
      }
      Ge(e, d), We(e, Math.min(Math.max(0, +t.boreDiameter || 0), 1.98 * c))
    }(n, t) : "pulley" === e ? function(e, t) {
      const n = Je[t.profile] || Je.GT2, r = Math.max(8, Math.round(+t.teeth || 20)),
        s = fe / r, o = r * n.pitch / Math.PI, a = .5 * Math.max(.2, o - 2 * n.pld),
        i = function(e) {
        const t = e.length, n = e.map(e => [+e[0], +e[1]]), r = Math.floor(t / 2);
        for (let s = 0; s < r; s++) {
const r=t-1-s,o=.5*(Math.abs(e[s][0])+Math.abs(e[r][0])),a=.5*(e[s][1]+e[r][1]);n[s]=[-o,a],n[r]=[o,a]}return t%2&&(n[r]=[0,+e[r][1]]),n
    }(n.points), l = Math.floor(i.length / 2), c = Math.abs(i[0][0]),
      u = Math.sqrt(Math.max(a * a - c * c, a * a * 1e-4)),
      h = function(e, t) {
      const n = e.length;
      if (n < 2) return [];
      const r = Math.max(...e.map(e => e[1])), s = [0, .55, 1], o = [0];
      for (const t of s.slice(1, -1)) {
          const a = r * t;
          let i = 1, l = 1 / 0;
          for (let t = 1; t < n - 1; t++) {
            const n = Math.abs(e[t][1] - a);
            n < l && (l = n, i = t) }
          i = Math.max(o.at(-1) + 1, Math.min(n - (s.length - o.length), i)), o.push(i)
        }
        o.push(n - 1);
        const a = t => {
          if (0 === t || t === n - 1) return [1, 0]
          ;
          let r = e[Math.max(0, t - 1)], s = e[Math.min(n - 1, t + 1)], o = s[0] - r[0], a = s[1] - r[1], i =
            Math.hypot(o, a) || 1;
          return [o / i, a / i]
        }, i = [];
        for (let n = 0; n + 1 < o.length; n++) {
          const r = o[n], s = o[n + 1], l = e.slice(r, s + 1), c = a(r), u = a(s);
          let f = fitPulleyFlank(l, c, u);
          const d = Math.hypot(f[3][0] - f[0][0], f[3][1] - f[0][1]),
            p = Math.max(d / 3, Math.min(.62 * d, Math.max(.42 * d, .28 * t))),
            m = (e, t) => {
            let n = t[0] - e[0], r = t[1] - e[1], s = Math.hypot(n, r)
          ;
          if (s > p && s > 1e-12) {
            const t = p / s;
            return [e[0] + n * t, e[1] + r * t] }
          return t.slice()
        };
        f = [f[0].slice(), m(f[0], f[1]), m(f[3], f[2]), f[3].slice()],
        i.push(Object.assign(f, { soft: !0 }))
      }
      return i
    }(i.slice(0, l + 1), n.pitch),
      f = h.slice().reverse().map(e => Object.assign(e.slice().reverse().map(e => [-e[0], e[1]]),
        { soft: !0 }
      )), d = [...h, ...f], p = [],
      m = (e, t) => {
      const n = [Math.cos(t), Math.sin(t)], r = [-Math.sin(t), Math.cos(t)], s = u - e[1]
        ;
        return [n[0] * s + r[0] * e[0], n[1] * s + r[1] * e[0], 0]
      };
      for (let e = 0; e < r; e++) {
        const t = e * s;
        for (const e of d) p.push(Object.assign(e.map(e => m(e, t)), { soft: !0 }));
        const n = m(i.at(-1), t), r = m(i[0], t + s);
        let o = Math.atan2(n[1], n[0]), l = Math.atan2(r[1], r[0])
        ;
        for (; l < o;) l += fe;
        p.push(_e(a, o, l))
      }
      Ge(e, p);
      const g = Math.max(.01, u - Math.max(...i.map(e => e[1])));
      We(e, Math.min(Math.max(0, +t.boreDiameter || 0), 1.98 * g))
    }(n, t) : "text" === e && cachedText(n, t.text);
    return n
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
export function buildReferenceSplinePrimitive(type, params = {}, applyAuthoredOriginOffset = true) {
  const n = qt(type, params);
  const data = et(type, n);
  if (applyAuthoredOriginOffset && type === "square") {
    const offset = [n.w, n.h, 0];
    for (const p of Object.values(data.vertices))
      for (let k = 0; k < 3; k++) p[k] += .5 * Math.max(0, +offset[k] || 0);
  }
  return data;
}
export { pe as resolvePrimitiveApprox, qt as normalizePrimitiveParams, Je as pulleyProfiles };

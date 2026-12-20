// Frozen verbatim JS reference implementations captured from index.html
// before moving adaptive spline sampling and Organic edge density into shared C++23.
// Used exclusively by tests/wasm-web-accel.mjs for numerical parity verification.

export const FAST_RMF_N = 16;

export function isStraightCubic(p0, p3, ha, hb) {
  const s = p3[0] - p0[0], o = p3[1] - p0[1], a = p3[2] - p0[2], i = s * s + o * o + a * a;
  if (!(i > 0 && Number.isFinite(i))) return false;
  const l = (ha[0] * s + ha[1] * o + ha[2] * a) / i;
  const c = 1 + (hb[0] * s + hb[1] * o + hb[2] * a) / i;
  if (l < -1e-12 || c > 1 + 1e-12 || l > c + 1e-12) return false;
  const u = 128 * Number.EPSILON, h = u * u * i;
  const f = e => {
    const t = o * e[2] - a * e[1], n = a * e[0] - s * e[2], r = s * e[1] - o * e[0];
    return t * t + n * n + r * r <= h * Math.max(i, e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
  };
  return f(ha) && f(hb);
}

const sub3 = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const mul3 = (a, s) => [a[0] * s, a[1] * s, a[2] * s];
const len3 = a => Math.hypot(a[0], a[1], a[2]);
const dist3 = (a, b) => len3(sub3(a, b));

export function cubicPoint(cp, t) {
  const [n, r, s, o] = cp, a = 1 - t, i = a * a, l = t * t;
  return [
    a * i * n[0] + 3 * i * t * r[0] + 3 * a * l * s[0] + l * t * o[0],
    a * i * n[1] + 3 * i * t * r[1] + 3 * a * l * s[1] + l * t * o[1],
    a * i * n[2] + 3 * i * t * r[2] + 3 * a * l * s[2] + l * t * o[2],
  ];
}

export function cubicDerivative(cp, t) {
  const [n, r, s, o] = cp, a = 1 - t;
  return [
    3 * a * a * (r[0] - n[0]) + 6 * a * t * (s[0] - r[0]) + 3 * t * t * (o[0] - s[0]),
    3 * a * a * (r[1] - n[1]) + 6 * a * t * (s[1] - r[1]) + 3 * t * t * (o[1] - s[1]),
    3 * a * a * (r[2] - n[2]) + 6 * a * t * (s[2] - r[2]) + 3 * t * t * (o[2] - s[2]),
  ];
}

export function cubicUnitTangent(cp, t, dir = 0) {
  let r = cubicDerivative(cp, t), s = len3(r);
  if (s > 1e-11) return mul3(r, 1 / s);
  const o = dir || (t >= 1 ? -1 : 1);
  for (let d = 1e-8; d <= 0.01; d *= 10) {
    r = cubicDerivative(cp, Math.max(0, Math.min(1, t + o * d)));
    s = len3(r);
    if (s > 1e-11) return mul3(r, 1 / s);
  }
  return [0, 0, 0];
}

export function cubicTurnRate(points) {
  const [p0, p1, p2, p3] = points, a = sub3(p1, p0), b = sub3(p2, p1), c = sub3(p3, p2);
  const d = p0.map((v, k) => p2[k] - 2 * p1[k] + v), e = p1.map((v, k) => p3[k] - 2 * p2[k] + v);
  return t => {
    const u = 1 - t, w0 = 3 * u * u, w1 = 6 * u * t, w2 = 3 * t * t;
    const x = w0 * a[0] + w1 * b[0] + w2 * c[0];
    const y = w0 * a[1] + w1 * b[1] + w2 * c[1];
    const z = w0 * a[2] + w1 * b[2] + w2 * c[2];
    const speed2 = x * x + y * y + z * z;
    if (speed2 < 1e-22) return 0;
    const dx = 6 * (u * d[0] + t * e[0]), dy = 6 * (u * d[1] + t * e[1]), dz = 6 * (u * d[2] + t * e[2]);
    return Math.hypot(y * dz - z * dy, z * dx - x * dz, x * dy - y * dx) / speed2;
  };
}

export function splineTurnIntegral(rate, lo, hi, tolerance, intervals) {
  let total = 0;
  function visit(a, b, left, middle, right, whole, eps, depth) {
    const m = (a + b) / 2, ml = rate((a + m) / 2), mr = rate((m + b) / 2);
    const first = (m - a) * (left + 4 * ml + middle) / 6;
    const last = (b - m) * (middle + 4 * mr + right) / 6;
    const sum = first + last;
    if (depth >= 22 || Math.abs(sum - whole) <= 15 * eps) {
      const theta = Math.max(0, sum + (sum - whole) / 15);
      total += theta;
      if (intervals) intervals.push({ b, theta });
      return;
    }
    visit(a, m, left, ml, middle, first, eps / 2, depth + 1);
    visit(m, b, middle, mr, right, last, eps / 2, depth + 1);
  }
  const left = rate(lo), middle = rate((lo + hi) / 2), right = rate(hi);
  visit(lo, hi, left, middle, right, (hi - lo) * (left + 4 * middle + right) / 6, tolerance, 0);
  return total;
}

export function splineTurnParameter(rate, table, target) {
  if (target <= 0) return 0;
  if (target >= table.total) return 1;
  let first = 0, last = table.table.length - 1;
  while (last - first > 1) {
    const m = (first + last) >> 1;
    if (table.table[m].theta < target) first = m; else last = m;
  }
  const start = table.table[first], end = table.table[last];
  let lo = start.t, hi = end.t;
  let t = lo + (hi - lo) * (target - start.theta) / (end.theta - start.theta);
  for (let i = 0; i < 24; i++) {
    const error = start.theta + splineTurnIntegral(rate, start.t, t, 1e-10) - target;
    if (Math.abs(error) < 1e-10) return t;
    if (error > 0) hi = t; else lo = t;
    const slope = rate(t), next = slope > 1e-12 ? t - error / slope : NaN;
    t = Number.isFinite(next) && next > lo && next < hi ? next : (lo + hi) / 2;
  }
  return t;
}

export function stationaryParameters(points) {
  const tolerance = 1e-9 * Math.max(1, dist3(points[1], points[0]), dist3(points[2], points[1]), dist3(points[3], points[2]));
  for (let axis = 0; axis < 3; axis++) {
    const a = points[1][axis] - points[0][axis];
    const b = points[2][axis] - points[1][axis];
    const c = points[3][axis] - points[2][axis];
    if (Math.min(a, b, c) > tolerance || Math.max(a, b, c) < -tolerance) return [];
  }
  const roots = [], speed = t => len3(cubicDerivative(points, t));
  let previous = speed(0), current = speed(1 / 256);
  for (let i = 1; i < 256; i++) {
    const next = speed((i + 1) / 256);
    if (current <= previous && current <= next) {
      let lo = (i - 1) / 256, hi = (i + 1) / 256;
      for (let j = 0; j < 40; j++) {
        const left = lo + (hi - lo) / 3, right = hi - (hi - lo) / 3;
        if (speed(left) < speed(right)) hi = right; else lo = left;
      }
      const t = (lo + hi) / 2;
      if (speed(t) <= tolerance && !roots.some(other => Math.abs(other - t) < 1e-6)) roots.push(t);
    }
    previous = current;
    current = next;
  }
  return roots;
}

export function balanceChordTurns(cp, seed, limit) {
  const n = seed.length - 1;
  if (n <= 1) return { ts: seed, error: 0 };
  const vec = () => new Float64Array(n + 1);
  const lo = vec(), diag = vec(), hi = vec(), phi = vec(), scale = vec();
  const D = vec(), L = vec(), B = vec(), rhs = vec(), ones = vec();
  const p = [], tangent = [], dir = [], len = vec();
  const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  const start = cubicUnitTangent(cp, 0), end = cubicUnitTangent(cp, 1);
  function measure(ts) {
    let sum = 0, min = Infinity, max = 0;
    for (let i = 0; i <= n; i++) {
      p[i] = cubicPoint(cp, ts[i]);
      if (!i) continue;
      const v = sub3(p[i], p[i - 1]), d = Math.hypot(v[0], v[1], v[2]);
      if (!(d > 0)) return { error: Infinity, cost: Infinity };
      len[i] = d;
      dir[i] = [v[0] / d, v[1] / d, v[2] / d];
      if (i === 1) continue;
      const a = dir[i - 1], b = dir[i];
      const angle = Math.atan2(Math.hypot(a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]), dot(a, b));
      sum += angle;
      min = Math.min(min, angle);
      max = Math.max(max, angle);
      phi[i - 1] = angle;
    }
    const mean = Math.min(limit, sum / (n - 1));
    let cost = 0;
    for (let i = 1; i < n; i++) cost += (phi[i] - mean) ** 2;
    const boundary = (v, d) => {
      const h = Math.hypot(...v);
      return h > 0 ? Math.acos(Math.max(-1, Math.min(1, dot(v, d) / h))) : 0;
    };
    const first = boundary(start, dir[1]), last = boundary(end, dir[n]);
    const head = Math.max(0, first - 0.5 * limit), tail = Math.max(0, last - 0.5 * limit);
    return {
      mean, cost: cost + head * head + tail * tail, error: Math.max(max - min, max - limit, head, tail),
      first, last, head, tail, excess: Math.max(max - limit, head, tail),
    };
  }
  let ts = seed, fit = measure(ts), damping = fit.error > 0.05 * limit ? 0.02 : 1e-5;
  for (let iter = 0; iter < 12 && fit.error > 1e-8 && Number.isFinite(fit.error); iter++) {
    for (let i = 1; i < n; i++) {
      tangent[i] = cubicDerivative(cp, ts[i]);
      scale[i] = Math.min(ts[i] - ts[i - 1], ts[i + 1] - ts[i]);
    }
    for (let i = 1; i < n; i++) {
      const a = dir[i], b = dir[i + 1], cos = dot(a, b), sin = Math.max(1e-12, Math.sin(phi[i]));
      const left = v => (dot(b, v) - cos * dot(a, v)) / (sin * len[i]);
      const right = v => (cos * dot(b, v) - dot(a, v)) / (sin * len[i + 1]);
      lo[i] = i === 1 ? 0 : left(tangent[i - 1]) * scale[i - 1];
      hi[i] = i === n - 1 ? 0 : right(tangent[i + 1]) * scale[i + 1];
      diag[i] = -(left(tangent[i]) + right(tangent[i])) * scale[i];
    }
    let delta = 0, weight = n - 1;
    for (let i = 1; i < n; i++) {
      const a = hi[i - 1], b = diag[i], c = lo[i + 1];
      let d = a * a + b * b + c * c + damping * limit * limit;
      let r = a * (fit.mean - phi[i - 1]) + b * (fit.mean - phi[i]) + c * (fit.mean - phi[i + 1]), h = a + b + c;
      if (i === 1 && fit.head > 0) {
        const pt = tangent[i], v = dir[1], s = scale[i] / (len[1] * Math.max(1e-12, Math.sin(fit.first)));
        const g = s * (Math.cos(fit.first) * dot(v, pt) - dot(start, pt) / Math.hypot(...start));
        d += g * g;
        r -= g * fit.head;
      }
      if (i === n - 1 && fit.tail > 0) {
        const pt = tangent[i], v = dir[n], s = scale[i] / (len[n] * Math.max(1e-12, Math.sin(fit.last)));
        const g = s * (dot(end, pt) / Math.hypot(...end) - Math.cos(fit.last) * dot(v, pt));
        d += g * g;
        r -= g * fit.tail;
      }
      let l = a * diag[i - 1] + b * lo[i];
      if (i > 2) {
        const z = hi[i - 1] * lo[i - 1];
        B[i] = z / D[i - 2];
        d -= B[i] * z;
        l -= L[i - 1] * z;
        r -= B[i] * rhs[i - 2];
        h -= B[i] * ones[i - 2];
      }
      L[i] = i > 1 ? l / D[i - 1] : 0;
      D[i] = d - L[i] * l;
      rhs[i] = r - L[i] * rhs[i - 1];
      ones[i] = h - L[i] * ones[i - 1];
      delta += (ones[i] * rhs[i] / D[i]) + phi[i] - fit.mean;
      weight -= ones[i] * ones[i] / D[i];
    }
    const shift = Math.min(limit - fit.mean, delta / Math.max(1e-12, weight));
    let step = 1;
    for (let i = n - 1; i > 0; i--) {
      rhs[i] = (rhs[i] + shift * ones[i]) / D[i] - L[i + 1] * rhs[i + 1] - (i + 2 < n ? B[i + 2] * rhs[i + 2] : 0);
      if (Math.abs(rhs[i]) > 0.45) step = Math.min(step, 0.45 / Math.abs(rhs[i]));
    }
    let accepted = false;
    for (let j = 0; j < 6; j++, step *= 0.5) {
      const next = ts.map((v, i) => v + step * rhs[i] * scale[i]);
      const trial = measure(next);
      if (trial.cost < fit.cost) {
        ts = next;
        fit = trial;
        accepted = true;
        damping = Math.max(1e-10, damping * 0.25);
        break;
      }
    }
    if (!accepted) break;
  }
  return { ts, error: fit.error, excess: fit.excess };
}

export function adaptiveCubicBreaks(e, t) {
  const s = (function (e, t) {
    const n = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
    const r = a => Math.hypot(...a);
    const scale = Math.max(...e.slice(1).map(pt => r(n(pt, e[0]))));
    if (!(scale > 0) || Math.min(r(n(e[1], e[0])), r(n(e[3], e[2]))) > 1e-5 * scale) return null;
    const o = 64 * Number.EPSILON * scale, a = t * Math.PI / 180;
    const i = e.map(pt => n(pt, e[0]));
    const l = [{ t: 0, position: e[0].slice() }];
    const c = [{ p: i, a: 0, b: 1, depth: 0 }];
    let u = false;
    const h = (v0, v1) => {
      const n0 = r(v0), n1 = r(v1);
      if (!n0 || !n1) return 0;
      const o0 = v0.map(x => x / n0), a0 = v1.map(x => x / n1);
      return Math.atan2(
        r([o0[1] * a0[2] - o0[2] * a0[1], o0[2] * a0[0] - o0[0] * a0[2], o0[0] * a0[1] - o0[1] * a0[0]]),
        o0[0] * a0[0] + o0[1] * a0[1] + o0[2] * a0[2]
      );
    };
    const f = (p0, p1) => p0.map((x, k) => 0.5 * (x + p1[k]));
    while (c.length) {
      const item = c.pop(), sp = item.p;
      const d = [n(sp[1], sp[0]), n(sp[2], sp[1]), n(sp[3], sp[2])].filter(v => r(v) > 0);
      let p = 0;
      for (let k = 1; k < d.length; k++) p += h(d[k - 1], d[k]);
      const m = Math.max(...sp.slice(1).map(pt => r(n(pt, sp[0]))));
      if (p > a && item.depth < 44 && m > o) {
        const e0 = f(sp[0], sp[1]), n0 = f(sp[1], sp[2]), r0 = f(sp[2], sp[3]);
        const o0 = f(e0, n0), a0 = f(n0, r0), i0 = f(o0, a0);
        const mid = 0.5 * (item.a + item.b);
        c.push(
          { p: [i0, a0, r0, sp[3]], a: mid, b: item.b, depth: item.depth + 1 },
          { p: [sp[0], e0, o0, i0], a: item.a, b: mid, depth: item.depth + 1 }
        );
        continue;
      }
      if (p > a) u = true;
      const g = item.b;
      const M = g === 1 ? e[3].slice() : cubicPoint(i, g).map((v, k) => v + e[0][k]);
      const b = l.at(-1);
      if (g !== 1 && r(n(M, b.position)) <= o) u = true;
      else {
        if (g === 1) while (l.length > 1 && r(n(M, l.at(-1).position)) <= o) { l.pop(); u = true; }
        l.push({ t: g, position: M });
      }
    }
    return l.map(item => ({ t: item.t, stationary: false, precisionLimited: u }));
  })(e, t);
  if (s && (s.length <= 2 || s[0].precisionLimited)) return s;
  const rate = cubicTurnRate(e);
  const o = (function (pts) {
    const st = stationaryParameters(pts), stops = [0, ...st, 1].sort((a, b) => a - b), r = [];
    for (let k = 1; k < stops.length; k++) {
      const a0 = stops[k - 1], b0 = stops[k];
      if (b0 - a0 > 1e-12) splineTurnIntegral(rate, a0, b0, 1e-9, r);
    }
    let acc = 0;
    const table = [{ t: 0, theta: 0 }];
    for (const seg of r) { acc += seg.theta; table.push({ t: seg.b, theta: acc }); }
    return { table, total: acc, stationary: st };
  })(e);
  const a = t * Math.PI / 180;
  const i = Math.max(1, Math.ceil(o.total / a - 1e-10));
  let l = [0];
  if (s && o.total > 2 * Math.PI + 1e-6) return s;
  for (let k = 1; k < i; k++) l.push(splineTurnParameter(rate, o, k * o.total / i));
  for (const st of o.stationary) {
    if (st > 1e-9 && st < 1 - 1e-9 && !l.some(v => Math.abs(v - st) < 1e-7)) l.push(st);
  }
  l.push(1);
  l.sort((x, y) => x - y);
  if (!o.stationary.length && i > 1) {
    let fit = balanceChordTurns(e, l, a), count = i;
    for (let pass = 0; pass < 10 && (fit.excess > 1e-6 || fit.error > (pass < 4 ? 1e-5 : 1e-4)); pass++) {
      count = pass < 4 ? count + 1 : Math.max(count + 1, Math.ceil(count * 1.12));
      const seed = [0];
      for (let j = 1; j < count; j++) seed.push(splineTurnParameter(rate, o, j * o.total / count));
      seed.push(1);
      const improve = trial => {
        const over = fit.excess > 1e-6, trialOver = trial.excess > 1e-6;
        if (over !== trialOver ? !trialOver : over ? trial.excess < fit.excess : trial.error < fit.error) fit = trial;
      };
      improve(balanceChordTurns(e, seed, a));
      if (fit.error > 0.001 && pass < 3) {
        for (const bias of [-0.45, 0.45]) {
          const shifted = [0];
          for (let j = 1; j < count; j++) shifted.push(splineTurnParameter(rate, o, (j + bias) * o.total / count));
          shifted.push(1);
          improve(balanceChordTurns(e, shifted, a));
        }
      }
    }
    l = fit.ts;
  }
  return l.map(v => ({
    t: v,
    stationary: o.stationary.some(st => Math.abs(st - v) < 1e-7),
    precisionLimited: undefined,
  }));
}

const organicTurns = new Float64Array(FAST_RMF_N);

export function organicDensity(out, offset, x, y, z, ax, ay, az, bx, by, bz) {
  const mx = x + bx - ax, my = y + by - ay, mz = z + bz - az;
  let px = 0, py = 0, pz = 0, total = 0, turn = 0, tx = ax, ty = ay, tz = az;
  if (tx === 0 && ty === 0 && tz === 0) { tx = mx; ty = my; tz = mz; }
  for (let j = 1; j <= FAST_RMF_N; j++) {
    const t = j / FAST_RMF_N, s = 1 - t, u = 3 * s * s * t, v = 3 * s * t * t, w = v + t * t * t;
    const cx = u * ax + v * bx + w * x, cy = u * ay + v * by + w * y, cz = u * az + v * bz + w * z;
    total += Math.sqrt((cx - px) ** 2 + (cy - py) ** 2 + (cz - pz) ** 2);
    px = cx; py = cy; pz = cz;
    let dx = s * s * ax + 2 * s * t * mx - t * t * bx;
    let dy = s * s * ay + 2 * s * t * my - t * t * by;
    let dz = s * s * az + 2 * s * t * mz - t * t * bz;
    if (j === FAST_RMF_N && bx === 0 && by === 0 && bz === 0) { dx = mx; dy = my; dz = mz; }
    if (dx !== 0 || dy !== 0 || dz !== 0) {
      const sin = Math.sqrt((ty * dz - tz * dy) ** 2 + (tz * dx - tx * dz) ** 2 + (tx * dy - ty * dx) ** 2);
      turn += Math.atan2(sin, tx * dx + ty * dy + tz * dz);
      tx = dx; ty = dy; tz = dz;
    }
    organicTurns[j - 1] = turn;
    out[offset + j - 1] = total;
  }
  const bend = Math.min(0.65, turn * 0.5), scale = turn ? bend / turn : 0;
  for (let j = 0; j < FAST_RMF_N; j++) {
    out[offset + j] = total > 0 ? (1 - bend) * out[offset + j] / total + scale * organicTurns[j] : (j + 1) / FAST_RMF_N;
  }
  out[offset + FAST_RMF_N - 1] = 1;
}

export function packOrganicDensity(verts, edges, count, start = 0, end = count) {
  const ids = new Uint32Array(edges.buffer, edges.byteOffset, edges.length);
  for (let i = start; i < end; i++) {
    const k = 8 * i, a = 4 * ids[k + 3], b = 4 * ids[k + 7], offset = 8 * count + i * FAST_RMF_N;
    const x = verts[b] - verts[a], y = verts[b + 1] - verts[a + 1], z = verts[b + 2] - verts[a + 2];
    const ax = edges[k], ay = edges[k + 1], az = edges[k + 2];
    const bx = edges[k + 4], by = edges[k + 5], bz = edges[k + 6];
    if (Math.max(ax * ax + ay * ay + az * az, bx * bx + by * by + bz * bz) <= 1e-12 * (x * x + y * y + z * z)) {
      edges[offset] = 0;
      continue;
    }
    organicDensity(edges, offset, x, y, z, ax, ay, az, bx, by, bz);
  }
}

export function organicEdgeSamples(p0, p3, ha, hb, n) {
  const ch = Math.hypot(p3[0] - p0[0], p3[1] - p0[1], p3[2] - p0[2]);
  const straight = ch > 1e-12 && Math.hypot(ha[0], ha[1], ha[2]) <= 1e-6 * ch && Math.hypot(hb[0], hb[1], hb[2]) <= 1e-6 * ch;
  const p1 = straight ? [p0[0] + (p3[0] - p0[0]) / 3, p0[1] + (p3[1] - p0[1]) / 3, p0[2] + (p3[2] - p0[2]) / 3] : [p0[0] + ha[0], p0[1] + ha[1], p0[2] + ha[2]];
  const p2 = straight ? [p0[0] + 2 * (p3[0] - p0[0]) / 3, p0[1] + 2 * (p3[1] - p0[1]) / 3, p0[2] + 2 * (p3[2] - p0[2]) / 3] : [p3[0] + hb[0], p3[1] + hb[1], p3[2] + hb[2]];
  const out = [];
  if (straight || n <= 1) {
    for (let i = 0; i <= n; i++) {
      const s = i / n;
      out.push({ t: s, bezierT: s, position: cubicPoint([p0, p1, p2, p3], s), exactTangent: cubicDerivative([p0, p1, p2, p3], s) });
    }
    return out;
  }
  const cum = new Float64Array(FAST_RMF_N + 1);
  organicDensity(cum, 1, p3[0] - p0[0], p3[1] - p0[1], p3[2] - p0[2], ha[0], ha[1], ha[2], hb[0], hb[1], hb[2]);
  for (let i = 0; i <= n; i++) {
    const s = i / n;
    let tBez;
    if (i === 0) tBez = 0;
    else if (i === n) tBez = 1;
    else {
      let lo = 0, hi = FAST_RMF_N;
      for (let step = 0; step < 4; step++) { const mid = (lo + hi) >> 1; if (cum[mid] <= s) lo = mid; else hi = mid; }
      const k0 = cum[lo], k1 = cum[hi], frac = k1 > k0 + 1e-12 ? (s - k0) / (k1 - k0) : 0;
      tBez = (lo + frac) / FAST_RMF_N;
    }
    out.push({ t: s, bezierT: tBez, position: cubicPoint([p0, p1, p2, p3], tBez), exactTangent: cubicDerivative([p0, p1, p2, p3], tBez) });
  }
  return out;
}

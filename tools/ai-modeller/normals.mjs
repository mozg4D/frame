/**
 * Native spline seam classification with CPU corner-fan accumulation.
 * Geometry and differential evaluation remain in the selected Frame source.
 * This is a CPU implementation of the shader's connected area-weighted fan
 * contract, not GPU readback or a claim of bit-identical packed GPU normals.
 */
function nativeSection(source, start, end) {
  const first = source.indexOf(start), last = source.indexOf(end, first + start.length);
  if (first < 0 || last <= first) throw Error('Frame normal source boundary changed: ' + start);
  return source.slice(first, last);
}

/** No polygon crease angle is involved: only explicitly classified seams split. */
export function splineCornerFans(positions, indices, hardPairs) {
  const corners = indices.length, vertices = positions.length / 3;
  if (!Number.isInteger(vertices) || corners % 3 || hardPairs.length % 2) throw Error('Invalid spline normal input');
  const parent = Uint32Array.from({length: corners}, (_, i) => i), faces = new Float64Array(corners);
  const root = i => { while (parent[i] !== i) { parent[i] = parent[parent[i]]; i = parent[i]; } return i; };
  const join = (a, b) => { a = root(a); b = root(b); if (a !== b) parent[Math.max(a, b)] = Math.min(a, b); };
  const next = c => c - c % 3 + (c + 1) % 3;
  const edgeKey = (a, b) => Math.min(a, b) + ':' + Math.max(a, b);
  const edges = new Map(), hard = new Set();
  for (let i = 0; i < hardPairs.length; i += 2) hard.add(edgeKey(hardPairs[i], hardPairs[i + 1]));
  for (let f = 0; f < corners; f += 3) {
    const ids = [indices[f], indices[f + 1], indices[f + 2]];
    if (ids.some(i => !Number.isInteger(i) || i < 0 || i >= vertices)) throw Error('Invalid spline normal index');
    const [a, b, c] = ids.map(i => i * 3);
    const ux = positions[b] - positions[a], uy = positions[b + 1] - positions[a + 1], uz = positions[b + 2] - positions[a + 2];
    const vx = positions[c] - positions[a], vy = positions[c + 1] - positions[a + 1], vz = positions[c + 2] - positions[a + 2];
    faces[f] = uy * vz - uz * vy; faces[f + 1] = uz * vx - ux * vz; faces[f + 2] = ux * vy - uy * vx;
    if (!faces.subarray(f, f + 3).every(Number.isFinite)) throw Error('Nonfinite spline face normal');
    // The native topology path ignores every edge of a repeated-index face.
    if (new Set(ids).size < 3) continue;
    for (let c = f; c < f + 3; c++) {
      const key = edgeKey(indices[c], indices[next(c)]);
      if (!edges.has(key)) edges.set(key, []);
      edges.get(key).push(c);
    }
  }
  for (const [key, adjacent] of edges) {
    // Native links cross only ordinary two-face, nondegenerate, smooth edges.
    if (adjacent.length !== 2 || hard.has(key)) continue;
    const [a, b] = adjacent, af = a - a % 3, bf = b - b % 3;
    if (!Math.hypot(...faces.subarray(af, af + 3)) || !Math.hypot(...faces.subarray(bf, bf + 3))) continue;
    for (const c of [a, next(a)]) join(c, indices[c] === indices[b] ? b : next(b));
  }
  const sums = new Float64Array(corners * 3), fanCounts = new Uint32Array(vertices);
  let fans = 0, zeroFans = 0;
  for (let c = 0; c < corners; c++) {
    const r = root(c), f = c - c % 3; parent[c] = r;
    for (let axis = 0; axis < 3; axis++) sums[r * 3 + axis] += faces[f + axis];
  }
  for (let c = 0; c < corners; c++) if (parent[c] === c) {
    fans++; fanCounts[indices[c]]++;
    const at = c * 3, length = Math.hypot(sums[at], sums[at + 1], sums[at + 2]);
    if (length) for (let axis = 0; axis < 3; axis++) sums[at + axis] /= length;
    else { sums[at + 2] = 1; zeroFans++; } // Native zero octahedral record decodes to +Z.
  }
  const cornerNormals = new Float32Array(corners * 3);
  for (let c = 0; c < corners; c++) cornerNormals.set(sums.subarray(parent[c] * 3, parent[c] * 3 + 3), c * 3);
  return {cornerNormals, aliases: parent, report: {
    shadingFans: fans, splitLogicalVertices: fanCounts.reduce((n, count) => n + Number(count > 1), 0),
    maxFansAtVertex: fanCounts.reduce((n, count) => Math.max(n, count), 0), zeroFans,
  }};
}

/**
 * Create once from loadKernel()'s K and html. The returned synchronous builder
 * substitutes for K.buildSplineSurface and adds cornerNormals/normalReport.
 */
export function createSplineNormalBuilder(K, html) {
  if (typeof html !== 'string' || typeof K?.buildSplineSurface?.cell !== 'function') throw Error('Frame source and spline kernel are required for normals');
  // Fail when the shader contract this small CPU fan implementation follows
  // changes, rather than silently applying a stale polygon or smoothing rule.
  for (const contract of ['return f.xyz*f.w;', 'if(flags[rep]!=0u){return 0xffffffffu;}',
    'if(creaseSettings.y==2.0){return select(0u,1u,patchHard(u,v));}']) {
    if (!html.includes(contract)) throw Error('Frame spline normal shader contract changed');
  }
  const native = new Function('K',
    nativeSection(html, 'function regularQuad(', '// Fan out only enough CPU cells') +
    '\nreturn {regularQuad,quadCrossTangents,quadSamplesMatch,patchHardPairs};')(K);
  // The numeric builder's own boundary sampler is private to this factory.
  // Retain its complete helper scope; no curve or parameter approximation is
  // reimplemented here. extractCells is unused by this sampler-only closure.
  const sampleBoundary = new Function(
    nativeSection(html, 'function f(e,t,n){\nconst{extractCells:r}=e,', 'function orientSurface(') +
    'return M;} return f({extractCells:null});')();
  return function buildSplineSurfaceWithNormals(data) {
    const started = performance.now(), resolved = K.buildSplineSurface.resolve(data), incident = new Map();
    resolved.fills.forEach((fill, i) => { for (const loop of fill.loops) for (const {edge} of loop) {
      if (!incident.has(edge)) incident.set(edge, []); incident.get(edge).push(i);
    }});
    const seams = new Map([...incident].filter(([, owners]) => owners.length === 2 && owners[0] !== owners[1]));
    const angle = Math.max(1, Math.min(180, Math.round(+data.approximation?.angle || 10)));
    // Use the ordinary CPU builder's own sampler. The worker's fast quad path
    // has a different sampling order; substituting it would alter geometry.
    const cells = resolved.fills.map(fill => K.buildSplineSurface.cell(data, fill, angle, undefined, false, seams));
    const sampleCache = new Map(), samples = new Map(), params = new Map();
    for (const edge of Object.keys(data.segments)) {
      const list = sampleBoundary(data, {edge, reversed: false}, angle, sampleCache);
      samples.set(edge, list); params.set(edge, list.map(sample => sample.t));
    }
    const quads = resolved.fills.map(fill => {
      const quad = native.regularQuad(data, fill);
      return quad && native.quadSamplesMatch(fill, params) ? quad : null;
    });
    const state = {data, cells: resolved, params, samples, quads, patchSeams: seams};
    // Frame evaluates recognized translational/ruled quad families through
    // their exact analytic cross field. The general ribbon field can differ,
    // notably on a translated cubic strip, so retain that native distinction.
    for (let i = 0; i < cells.length; i++) if (quads[i]) cells[i].crossTangents = native.quadCrossTangents(state, i);
    const mesh = K.buildSplineSurface(data, {cells: resolved, builtCells: cells});
    // Mirror only native boundary-key allocation, never surface evaluation or
    // triangulation. Check each resulting logical ID against the actual mesh.
    const keys = new Map(); let count = 0;
    for (const cell of cells) {
      const boundary = new Map(cell.boundary.map(([key, vertex]) => [vertex, key]));
      for (let vertex = 0; vertex < cell.positions.length / 3; vertex++) {
        const key = boundary.get(vertex); let id = key === undefined ? undefined : keys.get(key);
        if (id === undefined) { id = count++; if (key !== undefined) keys.set(key, id); }
        for (let axis = 0; axis < 3; axis++) if (Math.fround(cell.positions[vertex * 3 + axis]) !== mesh.positions[id * 3 + axis]) {
          throw Error('Native spline boundary allocation changed');
        }
      }
    }
    if (count * 3 !== mesh.positions.length) throw Error('Native spline vertex allocation changed');
    const patchHardEdges = native.patchHardPairs(data, samples, seams, cells, keys);
    const normals = splineCornerFans(mesh.positions, mesh.indices, patchHardEdges);
    return {...mesh, cornerNormals: normals.cornerNormals, patchHardEdges,
      normalReport: {method: 'native-cross-tangents-cpu-fans', nativeSeamClassifier: true,
        gpuReadback: false, polygonAngleRule: false, seamCurves: seams.size,
        analyticQuadCells: quads.filter(Boolean).length, hardSampledEdges: patchHardEdges.length / 2, ...normals.report,
        totalBuildWithNormalsMs: performance.now() - started}};
  };
}

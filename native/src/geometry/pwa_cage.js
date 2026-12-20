// Host for the unmodified production kernel and SPL1 codec embedded by pack_cage.py.
// Only spline data crosses the boundary. No JS modules, file or network API.
const performance = {now: Date.now};
class TextEncoder { encode(value) { return new Uint8Array(encodeUtf8(value)); } }
class TextDecoder { decode(bytes) { return decodeUtf8(bytes); } }
function structuredClone(value) {
  if (!value || typeof value !== 'object') return value;
  if (Array.isArray(value)) return value.map(structuredClone);
  const out = Object.create(null);
  for (const key of Object.keys(value)) out[key] = structuredClone(value[key]);
  return out;
}
// The bridge only transports bare cages. Generator options arrive separately.
const definitions = {spline: [null, null, {}]}, defaults = () => ({});
const _cpScratch = new Float64Array(12);
function _packCp(cp) {
  for (let i = 0; i < 4; ++i) {
    const p = cp[i];
    _cpScratch[3 * i] = p[0];
    _cpScratch[3 * i + 1] = p[1];
    _cpScratch[3 * i + 2] = p[2];
  }
  return _cpScratch.buffer;
}
globalThis.frameWasm = {
  splineAdaptiveBreaks(cp, angle) {
    const [tBuf, flagBuf] = nativeSplineAdaptiveBreaks(_packCp(cp), angle);
    const ts = new Float64Array(tBuf);
    const flags = new Uint8Array(flagBuf);
    const out = new Array(ts.length);
    for (let i = 0; i < ts.length; ++i) {
      const f = flags[i];
      out[i] = {t: ts[i], stationary: (f & 1) !== 0, precisionLimited: (f & 2) ? (f & 4) !== 0 : undefined};
    }
    return out;
  },
  splineStationaryParams(cp) {
    return Array.from(new Float64Array(nativeSplineStationaryParams(_packCp(cp))));
  },
  splineTurnIntegral(cp, lo, hi, tol) {
    return nativeSplineTurnIntegral(_packCp(cp), lo, hi, tol);
  }
};
const kernel = FrameSplineKernel(frameCubicNumber);
const FrameSpline = {K: () => kernel};

// Transfer the exact PWA alias order and triangle ranges to the DX12 host.
// The host performs all curved interior evaluation on its compute queue.
function desktopPatchBuffers(data, vertices, edges, virtual, cells, tasks, aliasCount, indices, ranges,
                             pairs, boundaryCount, edgeVert, divisions, sampleEdge) {
  const controls = new Float32Array(4 * vertices.length);
  const handles = new Float32Array(8 * (edges.length + virtual.length));
  packFastPatchControls(data, vertices, edges.concat(virtual), controls, handles);
  const boundary = new Float32Array(3 * boundaryCount);
  for (let i = 0; i < vertices.length; ++i) boundary.set(data.vertices[vertices[i]], 3*i);
  for (let i = 0; i < edges.length; ++i) {
    if (divisions[i] === 1) continue;
    const knots = sampleEdge(edges[i]);
    for (let j = 1; j < divisions[i]; ++j) boundary.set(knots[j].position, 3*edgeVert(i, false, j));
  }
  return [controls.buffer, handles.buffer, Uint32Array.from(cells).buffer, tasks.buffer,
    Uint32Array.from(indices).buffer, Uint32Array.from(ranges.flat()).buffer, pairs.buffer, boundary.buffer,
    Uint32Array.of(aliasCount).buffer];
}

function createPwaCageAdapter() {
  const codec = createFrameSplineCodec(['spline']);
  function scaleCage(data, scale) {
    function scalePoint(p) { for (let i = 0; i < 3; ++i) p[i] *= scale; }
    for (const p of Object.values(data.vertices)) scalePoint(p);
    for (const e of Object.values(data.segments)) { scalePoint(e.ha); scalePoint(e.hb); }
    for (const h of Object.values(data.freeHandles)) { scalePoint(h.in); scalePoint(h.out); }
    return data;
  }
  return function construct(type, settings, axisBuffer, buffers) {
    if (type === 'cad-plan') {
      const data = scaleCage(codec.decode(new Uint8Array(settings)).data, 1000);
      const cells = data.sourceCells?.length ? {fills:data.sourceCells} : kernel.buildSplineSurface.resolve(data);
      return compileFastPatchTopology(data, cells, {mode:'cad', lodScale:axisBuffer});
    }
    if (!buffers) {
      const profile = kernel.primitive(type, settings);
      return codec.encode({type:'spline', params:{}, data:scaleCage(profile, .001)}).buffer;
    }
    const [offset, start, end, capA, capB, roundA, roundB, angle, parallel, mesh] = new Float64Array(settings);
    const inputs = buffers.map(buffer => scaleCage(codec.decode(new Uint8Array(buffer)).data, 1000));
    const options = type === 'sweep' ? {movement: parallel ? 'parallel' : 'tangent'}
      : type === 'lathe' ? {angle} : {
        offset, 'start cap': !!capA, 'end cap': !!capB,
        'start fillet': start, 'end fillet': end,
        'start fillet type': roundA ? 'round' : 'flat', 'end fillet type': roundB ? 'round' : 'flat'
      };
    const axis = axisBuffer ? Array.from(new Float64Array(axisBuffer)) : null;
    const direct = type === 'extrude' && directProfiles(kernel, inputs, options);
    if (direct && mesh) return [direct.surface.vertices.buffer, direct.surface.indices.buffer];
    const {data, resolved} = direct || generateProfiles(kernel, {type, inputs, params: options, axis});
    const plan = resolved || (direct && kernel.translatedRingCells(data)) || kernel.buildSplineSurface.resolve(data);
    if (mesh && !plan?.fills?.length) throw Error('Generator produced no surface cells');
    // Keep evaluated loops transient. Authored HASH records contain generator inputs only.
    data.sourceCells = plan?.fills || [];
    return codec.encode({type:'spline', params:{}, data:scaleCage(data, .001)}).buffer;
  };
}

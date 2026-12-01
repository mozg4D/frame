/** Sparse native cubic heart buckle, in millimetres. No saved surface cells. */
const add = (a, b) => a.map((v, i) => v + b[i]);
const sub = (a, b) => a.map((v, i) => v - b[i]);
const mul = (a, s) => a.map(v => v * s);
const dot = (a, b) => a.reduce((sum, v, i) => sum + v * b[i], 0);
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const length = a => Math.hypot(...a);
function unit(a, label = 'direction') {
  if (!Array.isArray(a) || a.length !== 3 || !a.every(Number.isFinite) || length(a) < 1e-10) throw Error('Invalid buckle ' + label);
  return mul(a, 1 / length(a));
}
const KAPPA = 4 * (Math.sqrt(2) - 1) / 3;
const silver = {name: 'Polished silver buckle', color: [.79, .79, .77], roughness: .18, metallic: 1};

/**
 * Returns independently editable heart-ring and pin components.
 * u points right and v toward the lobes in the heart plane; normal faces out.
 * width/height are the overall tube silhouette, not the centreline dimensions.
 * The input frame is orthogonalized without changing the positive u/v sides.
 */
export function createBuckle(K, {
  center = [0, 0, 0], u = [1, 0, 0], v = [0, 1, 0], normal,
  width = 30, height = 30, tubeRadius = 1.05, bulge = .9,
  approximation = 6, idPrefix = 'buckle', material = silver,
} = {}) {
  if (!Array.isArray(center) || center.length !== 3 || !center.every(Number.isFinite)) throw Error('Invalid buckle center');
  for (const [name, value] of Object.entries({width, height, tubeRadius, approximation})) {
    if (!Number.isFinite(value) || value <= 0) throw Error('Invalid buckle ' + name);
  }
  if (approximation < 1 || approximation > 180 || !Number.isFinite(bulge) || Math.min(width, height) < tubeRadius * 12) throw Error('Invalid buckle proportions or approximation');
  if (typeof idPrefix !== 'string' || !idPrefix) throw Error('Invalid buckle idPrefix');
  const U = unit(u, 'u'), inputV = unit(v, 'v');
  const V = unit(sub(inputV, mul(U, dot(inputV, U))), 'v'), N = unit(cross(U, V));
  if (normal && dot(N, unit(normal, 'normal')) < .99) throw Error('Buckle normal must face u cross v');
  const worldVector = p => add(add(mul(U, p[0]), mul(V, p[1])), mul(N, p[2]));
  const world = p => add(center, worldVector(p));
  const W = width - 2 * tubeRadius, H = height - 2 * tubeRadius;
  const depth = (x, y) => bulge * (1 - .65 * (2 * x / W) ** 2 - .35 * (2 * y / H) ** 2);
  const depthSlope = (x, y, tx, ty) => -8 * bulge * (.65 * x * tx / (W * W) + .35 * y * ty / (H * H));
  const cage = K.createSplineData({angle: approximation});

  // Eight useful shape stations: cleft, right crown, right side, lower right,
  // tip, lower left, left side, left crown. Tangents make a soft cleft and a
  // tightly rounded lower point, retaining genuine hollow tube topology.
  const profile = [
    [0, .29, 1, 0], [.275, .5, 1, 0], [.5, .235, 0, -1], [.325, -.16, -.68, -.733],
    [0, -.5, -1, 0], [-.325, -.16, -.68, .733], [-.5, .235, 0, 1], [-.275, .5, 1, 0],
  ];
  const stations = profile.map(([px, py, tx, ty]) => {
    const x = px * W, y = py * H, planarTangent = unit([tx * W, ty * H, 0]);
    const tangent = unit([planarTangent[0], planarTangent[1], depthSlope(x, y, planarTangent[0], planarTangent[1])]);
    const outward = [-planarTangent[1], planarTangent[0], 0], front = unit(cross(tangent, outward));
    const origin = [x, y, depth(x, y)];
    const points = [outward, front, mul(outward, -1), mul(front, -1)].map(axis => add(origin, mul(axis, tubeRadius)));
    return {origin, tangent, outward, front, points, ids: points.map(p => K.addSplineVertex(cage, world(p)))};
  });
  for (const station of stations) {
    const q = K.addSplineSequence(cage, true);
    const tangents = [station.front, mul(station.outward, -1), mul(station.front, -1), station.outward];
    for (let j = 0; j < 4; j++) {
      const k = (j + 1) % 4;
      const id = K.addSplineSegment(cage, q, station.ids[j], station.ids[k],
        worldVector(mul(tangents[j], tubeRadius * KAPPA)), worldVector(mul(tangents[k], -tubeRadius * KAPPA)));
      cage.segments[id].soft = true;
    }
  }
  for (let j = 0; j < 4; j++) {
    const q = K.addSplineSequence(cage, true);
    for (let i = 0; i < stations.length; i++) {
      const k = (i + 1) % stations.length, a = stations[i], b = stations[k];
      const chord = length(sub(b.points[j], a.points[j]));
      const start = i === 4 ? .12 : i === 0 ? .25 : .37;
      const end = k === 4 ? .12 : k === 0 ? .25 : .37;
      const id = K.addSplineSegment(cage, q, a.ids[j], b.ids[j],
        worldVector(mul(a.tangent, chord * start)), worldVector(mul(b.tangent, -chord * end)));
      cage.segments[id].soft = true;
    }
  }

  // A short round tongue enters from the left, above the strap-facing plane.
  // Its hidden heel overlaps the tube; its finite flat tip remains editable.
  const pin = K.createSplineData({angle: approximation}), pinRadius = tubeRadius * .57;
  const pinStart = [-.475 * W, .10 * H, depth(-.475 * W, .10 * H) + tubeRadius * .25];
  const pinEnd = [-.18 * W, .075 * H, depth(-.18 * W, .075 * H) + tubeRadius * .45];
  const pinDirection = unit(sub(pinEnd, pinStart)), pinAcross = unit(cross([0, 0, 1], pinDirection)), pinFront = unit(cross(pinDirection, pinAcross));
  const pinDirections = [pinAcross, pinFront, mul(pinAcross, -1), mul(pinFront, -1)];
  const pinTangents = [pinFront, mul(pinAcross, -1), mul(pinFront, -1), pinAcross];
  const pinRows = [pinStart, pinEnd].map(origin => {
    const points = pinDirections.map(axis => add(origin, mul(axis, pinRadius)));
    const ids = points.map(p => K.addSplineVertex(pin, world(p))), q = K.addSplineSequence(pin, true);
    for (let i = 0; i < 4; i++) {
      const j = (i + 1) % 4, id = K.addSplineSegment(pin, q, ids[i], ids[j],
        worldVector(mul(pinTangents[i], pinRadius * KAPPA)), worldVector(mul(pinTangents[j], -pinRadius * KAPPA)));
      pin.segments[id].soft = true;
    }
    return ids;
  });
  const pinDelta = mul(sub(pinEnd, pinStart), 1 / 3);
  for (let i = 0; i < 4; i++) {
    const id = K.addSplineSegment(pin, K.addSplineSequence(pin), pinRows[0][i], pinRows[1][i], worldVector(pinDelta), worldVector(mul(pinDelta, -1)));
    pin.segments[id].soft = true;
  }
  return [
    {id: idPrefix + '-heart', name: 'Heart buckle — silver ring', material: structuredClone(material), cage,
      landmarks: {cleft: stations[0].ids, rightCrown: stations[1].ids, tip: stations[4].ids, leftCrown: stations[7].ids}},
    {id: idPrefix + '-pin', name: 'Heart buckle — pin', material: structuredClone(material), cage: pin,
      landmarks: {heel: pinRows[0], tip: pinRows[1]}},
  ];
}

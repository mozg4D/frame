/**
 * Sparse, editable exterior study of the supplied Mary Jane references.
 *
 * All geometry is ordinary Frame cubic cage data. No surface cells, mesh,
 * primitive provenance, lining, stitches, or tread are stored in the model.
 * Millimetres; +X is the outside of this right shoe, +Y up, +Z toward the toe.
 */
const add = (a, b) => a.map((v, i) => v + b[i]);
const sub = (a, b) => a.map((v, i) => v - b[i]);
const mul = (a, s) => a.map(v => v * s);
const length = a => Math.hypot(...a);
const unit = a => mul(a, 1 / (length(a) || 1));

const upperMaterial = {name: 'Mauve upper', color: [.46, .285, .385], roughness: .34, metallic: 0};
const soleMaterial = {name: 'Mauve sole', color: [.32, .195, .265], roughness: .48, metallic: 0};
const tipMaterial = {name: 'Heel rubber', color: [.105, .078, .074], roughness: .76, metallic: 0};

/** Smooth closed cubic contour with chord-scaled, collinear endpoint tangents. */
function ring(K, cage, points, {border = false} = {}) {
  const sequence = K.addSplineSequence(cage, true);
  const ids = points.map(p => K.addSplineVertex(cage, p));
  const n = points.length;
  const tangents = points.map((p, i) => {
    const before = points[(i + n - 1) % n], after = points[(i + 1) % n];
    return unit(add(unit(sub(p, before)), unit(sub(after, p))));
  });
  const edges = ids.map((id, i) => {
    const j = (i + 1) % n, chord = length(sub(points[j], points[i]));
    const edge = K.addSplineSegment(cage, sequence, id, ids[j], mul(tangents[i], chord * .34), mul(tangents[j], -chord * .34));
    cage.segments[edge].soft = true;
    if (border) cage.segments[edge].boundary = true;
    return edge;
  });
  return {ids, edges, points};
}

function span(K, cage, a, b, ha = [0, 0, 0], hb = [0, 0, 0], {soft = true, border = false} = {}) {
  const q = K.addSplineSequence(cage);
  const id = K.addSplineSegment(cage, q, a, b, ha, hb);
  cage.segments[id].soft = soft;
  if (border) cage.segments[id].boundary = true;
  return id;
}

function scalePoints(points, scale) {
  return points.map(p => p.map((v, axis) => v * scale[axis]));
}

function component(id, name, material, cage, landmarks = {}) {
  return {id, name, material: structuredClone(material), cage, landmarks};
}

/**
 * Build the reference-inspired first modelling study.
 * Parameters scale the sparse cage in physical units; shape edits then use
 * the native points and tangent handles, including the named landmarks.
 */
export async function createShoe(K, {length: shoeLength = 260, width = 92, height = 182, approximation = 6} = {}) {
  for (const [name, value] of Object.entries({length: shoeLength, width, height, approximation})) {
    if (!Number.isFinite(value) || value <= 0) throw new Error(`Invalid shoe ${name}`);
  }
  const scale = [width / 92, height / 182, shoeLength / 260];
  const points = data => scalePoints(data, scale);
  const vector = p => p.map((v, axis) => v * scale[axis]);
  const newCage = () => K.createSplineData({angle: approximation});

  // Twelve stations around the sole perimeter. The two sides are authored
  // independently: the inside waist and toe are deliberately narrower.
  const basePoints = points([
    [0, 16, 130], [31, 14, 121], [46, 14, 82], [43, 16, 25],
    [31, 69, -45], [27, 93, -100], [0, 98, -130],
    [-27, 93, -100], [-29, 69, -45], [-39, 16, 25], [-43, 14, 82], [-29, 14, 121],
  ]);
  const shoulderPoints = points([
    [0, 40, 125], [31, 44, 116], [45, 43, 76], [43, 45, 23],
    [34, 96, -47], [31, 139, -107], [0, 143, -136],
    [-30, 139, -107], [-31, 96, -47], [-38, 45, 23], [-42, 43, 76], [-29, 44, 116],
  ]);
  const mouthPoints = points([
    [0, 56, 75], [26, 54, 69], [36, 53, 46], [35, 77, -1],
    [28, 117, -65], [23, 166, -111], [0, 182, -125],
    [-23, 166, -111], [-27, 117, -65], [-32, 77, -1], [-33, 53, 46], [-24, 54, 69],
  ]);
  const upper = newCage();
  const lower = ring(K, upper, basePoints, {border: true});
  const shoulder = ring(K, upper, shoulderPoints);
  const mouth = ring(K, upper, mouthPoints, {border: true});
  for (let i = 0; i < basePoints.length; i++) {
    const a = basePoints[i], b = shoulderPoints[i], c = mouthPoints[i];
    const tangent = unit(sub(c, a));
    const l0 = length(sub(b, a)), l1 = length(sub(c, b));
    const radial = unit([a[0], 0, a[2] + 15 * scale[2]]);
    const bottomDirection = unit(add([0, 1, 0], mul(radial, .10)));
    const topDirection = i <= 2 || i >= 10 ? unit(vector([-.18 * Math.sign(c[0]), .03, -1])) : tangent;
    span(K, upper, lower.ids[i], shoulder.ids[i], mul(bottomDirection, l0 * .34), mul(tangent, -l0 * .34));
    span(K, upper, shoulder.ids[i], mouth.ids[i], mul(tangent, l1 * .34), mul(topDirection, -l1 * .34));
  }

  const sole = newCage();
  const soleTop = ring(K, sole, basePoints, {border: true});
  const soleBottomPoints = basePoints.map((p, i) => {
    const thickness = (i <= 3 || i >= 9 ? 11 : 8) * scale[1];
    return [p[0] * .985, p[1] - thickness, p[2]];
  });
  const soleBottom = ring(K, sole, soleBottomPoints);
  for (let i = 0; i < 12; i++) {
    const delta = sub(soleBottomPoints[i], basePoints[i]);
    span(K, sole, soleTop.ids[i], soleBottom.ids[i], mul(delta, 1 / 3), mul(delta, -1 / 3), {soft: false});
  }
  // Five broad underside cross-curves close the visible sole, without an
  // insole or a second hidden top skin. They reuse all existing anchors.
  for (let i = 1; i < 6; i++) {
    const j = 12 - i;
    span(K, sole, soleBottom.ids[i], soleBottom.ids[j]);
  }
  // Two non-planar underside sectors otherwise admit competing cycles in
  // the native open-cage resolver. Diagonals disambiguate them without new
  // control vertices or a hidden top cap.
  for (const [i, j] of [[1, 10], [4, 7]]) span(K, sole, soleBottom.ids[i], soleBottom.ids[j]);

  const heel = newCage();
  const heelRings = [
    [[0, 6, -89], [14, 6, -104], [0, 6, -119], [-14, 6, -104]],
    [[0, 31, -91], [13, 31, -105], [0, 31, -120], [-13, 31, -105]],
    [[0, 82, -76], [26, 90, -104], [0, 94, -128], [-26, 90, -104]],
  ].map(p => ring(K, heel, points(p), {border: true}));
  // The middle ring controls the waisted heel; upper and lower patches share
  // an exact tangent direction at each of its four points.
  for (let i = 0; i < 4; i++) {
    const a = heelRings[0].points[i], b = heelRings[1].points[i], c = heelRings[2].points[i];
    const middle = unit(sub(c, a));
    const low = length(sub(b, a)), high = length(sub(c, b));
    span(K, heel, heelRings[0].ids[i], heelRings[1].ids[i], vector([0, 8, 0]), mul(middle, -low * .25));
    span(K, heel, heelRings[1].ids[i], heelRings[2].ids[i], mul(middle, high * .25), vector([0, -20, 0]));
  }
  // Only terminal rims are open. The ordinary ring at the waist is shared.
  for (const id of heelRings[1].edges) delete heel.segments[id].boundary;

  const tip = newCage();
  const tipBottom = ring(K, tip, points([[0, 0, -89], [14, 0, -104], [0, 0, -119], [-14, 0, -104]]));
  const tipTop = ring(K, tip, heelRings[0].points, {border: true});
  for (let i = 0; i < 4; i++) span(K, tip, tipBottom.ids[i], tipTop.ids[i], [0, 0, 0], [0, 0, 0], {soft: false});

  const strap = newCage();
  const strapRows = [
    [[-30, 102, -58], [0, 147, -48], [34, 102, -58]],
    [[-30, 93, -42], [0, 138, -32], [34, 93, -42]],
  ].map(row => points(row));
  const strapIds = strapRows.map(row => row.map(p => K.addSplineVertex(strap, p)));
  for (let r = 0; r < 2; r++) {
    span(K, strap, strapIds[r][0], strapIds[r][1], vector([0, 23, 0]), vector([-17, 0, 0]));
    span(K, strap, strapIds[r][1], strapIds[r][2], vector([19, 0, 0]), vector([0, 23, 0]));
  }
  for (let i = 0; i < 3; i++) span(K, strap, strapIds[0][i], strapIds[1][i]);

  return {
    schema: 'frame-ai-cage/1', name: 'Mary Jane — exterior spline study', units: 'mm',
    components: [
      component('upper', 'Upper — open exterior', upperMaterial, upper, {soleRim: lower.ids, shoulder: shoulder.ids, opening: mouth.ids}),
      component('sole', 'Sole — exterior and underside', soleMaterial, sole, {upperRim: soleTop.ids, lowerRim: soleBottom.ids}),
      component('heel', 'Heel — sculpted exterior', upperMaterial, heel, {bottom: heelRings[0].ids, waist: heelRings[1].ids, top: heelRings[2].ids}),
      component('heel-tip', 'Heel tip', tipMaterial, tip),
      component('strap', 'Instep strap — exterior', upperMaterial, strap, {front: strapIds[1], rear: strapIds[0]}),
    ],
    references: [],
    metadata: {
      axes: {x: 'width, positive outside', y: 'up', z: 'forward toward toe'},
      dimensionsAreAssumed: true,
      referenceBasis: 'Six supplied mauve Mary Jane views; first hand-authored exterior study.',
      scope: 'Exterior only. Open upper; no lining, insole, stitches, tread, or buckle yet.',
      expectedOpenings: ['upper: opening and sole rim', 'sole: upper rim', 'heel: terminal rims', 'heel-tip: top rim', 'strap: perimeter'],
      surfaceDirection: {
        policy: 'Native open-patch winding is preserved; the CPU preview renders both sides.',
        observedAtDefaultParameters: {upper: 'outward', sole: 'inward', heel: 'inward', 'heel-tip': 'inward', strap: 'inward'},
      },
      authoring: {length: shoeLength, width, height, approximation},
    },
  };
}

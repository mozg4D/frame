// Frozen CPU references from U3ah for the WebGPU acceleration and HDR parity tests.
// Binned-SAH Child-Pair BVH2 builder for canonical Frame GPU geometry.
function buildChildPairBLAS(positions, packedNormals, renderIndices, partFaceStarts, partCounts) {
  let totalTris = 0;
  for (let p = 0; p < partCounts.length; p++) totalTris += (partCounts[p] / 3) | 0;
  if (totalTris === 0) {
    return {
      nodes: new Float32Array(16),
      triGeom: new Float32Array(12),
      triShading: new Uint32Array(4),
      boundsMin: [0, 0, 0],
      boundsMax: [0, 0, 0],
      nodeCount: 1,
      triCount: 0,
      isClosed: false
    };
  }
  const srcV0 = new Float32Array(totalTris * 3);
  const srcE1 = new Float32Array(totalTris * 3);
  const srcE2 = new Float32Array(totalTris * 3);
  const srcNorm = new Uint32Array(totalTris * 3);
  const srcFace = new Uint32Array(totalTris);
  const bMinX = new Float32Array(totalTris), bMinY = new Float32Array(totalTris), bMinZ = new Float32Array(totalTris);
  const bMaxX = new Float32Array(totalTris), bMaxY = new Float32Array(totalTris), bMaxZ = new Float32Array(totalTris);
  const centX = new Float32Array(totalTris), centY = new Float32Array(totalTris), centZ = new Float32Array(totalTris);
  const perm = new Uint32Array(totalTris);

  let gMinX = Infinity, gMinY = Infinity, gMinZ = Infinity;
  let gMaxX = -Infinity, gMaxY = -Infinity, gMaxZ = -Infinity;
  // O(1)-memory oriented closed-manifold check: paired directed edges (u->v, v->u) cancel to zero.
  let edgeSum1 = 0, edgeSum2 = 0, signedVol6 = 0;
  let tOut = 0;
  for (let p = 0; p < partCounts.length; p++) {
    const packed = packedNormals[p], indices = renderIndices[p], faceBase = partFaceStarts[p];
    const tris = (partCounts[p] / 3) | 0;
    for (let f = 0; f < tris; f++) {
      const c = f * 3;
      const a0 = indices[c], a1 = indices[c + 1], a2 = indices[c + 2];
      const lv0 = packed[a0 * 2], lv1 = packed[a1 * 2], lv2 = packed[a2 * 2];
      const v0 = lv0 * 3, v1 = lv1 * 3, v2 = lv2 * 3;
      const x0 = positions[v0], y0 = positions[v0 + 1], z0 = positions[v0 + 2];
      const x1 = positions[v1], y1 = positions[v1 + 1], z1 = positions[v1 + 2];
      const x2 = positions[v2], y2 = positions[v2 + 1], z2 = positions[v2 + 2];
      for (let e = 0; e < 3; e++) {
        const ea = e === 0 ? lv0 : (e === 1 ? lv1 : lv2);
        const eb = e === 0 ? lv1 : (e === 1 ? lv2 : lv0);
        const s = ea < eb ? 1 : -1;
        const lo = ea < eb ? ea : eb, hi = ea < eb ? eb : ea;
        let h1 = Math.imul(lo ^ 0x9e3779b9, 0x85ebca6b) ^ Math.imul(hi ^ 0xc2b2ae35, 0x27d4eb2d);
        h1 = Math.imul(h1 ^ (h1 >>> 15), 0x2c1b3c6d);
        let h2 = Math.imul(hi ^ 0x517cc1b7, 0x1b873593) ^ Math.imul(lo ^ 0x165667b1, 0xcc9e2d51);
        h2 = Math.imul(h2 ^ (h2 >>> 16), 0x846ca68b);
        edgeSum1 = (edgeSum1 + s * (h1 | 0)) | 0;
        edgeSum2 = (edgeSum2 + s * (h2 | 0)) | 0;
      }
      signedVol6 += x0 * (y1 * z2 - z1 * y2) + y0 * (z1 * x2 - x1 * z2) + z0 * (x1 * y2 - y1 * x2);
      const o3 = tOut * 3;
      srcV0[o3] = x0; srcV0[o3 + 1] = y0; srcV0[o3 + 2] = z0;
      srcE1[o3] = x1 - x0; srcE1[o3 + 1] = y1 - y0; srcE1[o3 + 2] = z1 - z0;
      srcE2[o3] = x2 - x0; srcE2[o3 + 1] = y2 - y0; srcE2[o3 + 2] = z2 - z0;
      srcNorm[o3] = packed[a0 * 2 + 1];
      srcNorm[o3 + 1] = packed[a1 * 2 + 1];
      srcNorm[o3 + 2] = packed[a2 * 2 + 1];
      srcFace[tOut] = faceBase + f;
      const mnx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
      const mny = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
      const mnz = z0 < z1 ? (z0 < z2 ? z0 : z2) : (z1 < z2 ? z1 : z2);
      const mxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
      const mxy = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
      const mxz = z0 > z1 ? (z0 > z2 ? z0 : z2) : (z1 > z2 ? z1 : z2);
      bMinX[tOut] = mnx; bMinY[tOut] = mny; bMinZ[tOut] = mnz;
      bMaxX[tOut] = mxx; bMaxY[tOut] = mxy; bMaxZ[tOut] = mxz;
      centX[tOut] = (mnx + mxx) * 0.5;
      centY[tOut] = (mny + mxy) * 0.5;
      centZ[tOut] = (mnz + mxz) * 0.5;
      if (mnx < gMinX) gMinX = mnx; if (mny < gMinY) gMinY = mny; if (mnz < gMinZ) gMinZ = mnz;
      if (mxx > gMaxX) gMaxX = mxx; if (mxy > gMaxY) gMaxY = mxy; if (mxz > gMaxZ) gMaxZ = mxz;
      perm[tOut] = tOut;
      tOut++;
    }
  }

  const BINS = 12;
  const binCount = new Int32Array(BINS);
  const binMinX = new Float32Array(BINS), binMinY = new Float32Array(BINS), binMinZ = new Float32Array(BINS);
  const binMaxX = new Float32Array(BINS), binMaxY = new Float32Array(BINS), binMaxZ = new Float32Array(BINS);
  const rightArea = new Float32Array(BINS);
  const rightCnt = new Int32Array(BINS);

  const maxNodes = Math.max(1, totalTris * 2);
  const rawNodes = new Float32Array(maxNodes * 16);
  const rawWords = new Uint32Array(rawNodes.buffer);
  let nodeCount = 0;

  const EMPTY_MIN = 1e30, EMPTY_MAX = -1e30, EMPTY_CNT = 0xffffffff;

  function boxArea(x0, y0, z0, x1, y1, z1) {
    const dx = x1 - x0, dy = y1 - y0, dz = z1 - z0;
    return dx * dy + dy * dz + dz * dx;
  }

  function partition(start, count) {
    let cMinX = Infinity, cMinY = Infinity, cMinZ = Infinity;
    let cMaxX = -Infinity, cMaxY = -Infinity, cMaxZ = -Infinity;
    for (let i = start, end = start + count; i < end; i++) {
      const id = perm[i], cx = centX[id], cy = centY[id], cz = centZ[id];
      if (cx < cMinX) cMinX = cx; if (cy < cMinY) cMinY = cy; if (cz < cMinZ) cMinZ = cz;
      if (cx > cMaxX) cMaxX = cx; if (cy > cMaxY) cMaxY = cy; if (cz > cMaxZ) cMaxZ = cz;
    }
    const ex = cMaxX - cMinX, ey = cMaxY - cMinY, ez = cMaxZ - cMinZ;
    let bestCost = Infinity, bestAxis = -1, bestSplit = 0, bestScale = 0, bestMin = 0;
    const end = start + count;
    for (let axis = 0; axis < 3; axis++) {
      const ext = axis === 0 ? ex : axis === 1 ? ey : ez;
      if (ext <= 1e-12) continue;
      const cMin = axis === 0 ? cMinX : axis === 1 ? cMinY : cMinZ;
      const scale = BINS / ext;
      const cArr = axis === 0 ? centX : axis === 1 ? centY : centZ;
      for (let b = 0; b < BINS; b++) {
        binCount[b] = 0;
        binMinX[b] = Infinity; binMinY[b] = Infinity; binMinZ[b] = Infinity;
        binMaxX[b] = -Infinity; binMaxY[b] = -Infinity; binMaxZ[b] = -Infinity;
      }
      for (let i = start; i < end; i++) {
        const id = perm[i];
        let b = ((cArr[id] - cMin) * scale) | 0;
        if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
        binCount[b]++;
        const x0 = bMinX[id], y0 = bMinY[id], z0 = bMinZ[id], x1 = bMaxX[id], y1 = bMaxY[id], z1 = bMaxZ[id];
        if (x0 < binMinX[b]) binMinX[b] = x0; if (y0 < binMinY[b]) binMinY[b] = y0; if (z0 < binMinZ[b]) binMinZ[b] = z0;
        if (x1 > binMaxX[b]) binMaxX[b] = x1; if (y1 > binMaxY[b]) binMaxY[b] = y1; if (z1 > binMaxZ[b]) binMaxZ[b] = z1;
      }
      let rMinX = Infinity, rMinY = Infinity, rMinZ = Infinity, rMaxX = -Infinity, rMaxY = -Infinity, rMaxZ = -Infinity, rC = 0;
      for (let b = BINS - 1; b > 0; b--) {
        rC += binCount[b];
        if (binCount[b] > 0) {
          if (binMinX[b] < rMinX) rMinX = binMinX[b]; if (binMinY[b] < rMinY) rMinY = binMinY[b]; if (binMinZ[b] < rMinZ) rMinZ = binMinZ[b];
          if (binMaxX[b] > rMaxX) rMaxX = binMaxX[b]; if (binMaxY[b] > rMaxY) rMaxY = binMaxY[b]; if (binMaxZ[b] > rMaxZ) rMaxZ = binMaxZ[b];
        }
        rightCnt[b] = rC;
        rightArea[b] = rC > 0 ? boxArea(rMinX, rMinY, rMinZ, rMaxX, rMaxY, rMaxZ) : 0;
      }
      let lMinX = Infinity, lMinY = Infinity, lMinZ = Infinity, lMaxX = -Infinity, lMaxY = -Infinity, lMaxZ = -Infinity, lC = 0;
      for (let b = 0; b < BINS - 1; b++) {
        lC += binCount[b];
        if (binCount[b] > 0) {
          if (binMinX[b] < lMinX) lMinX = binMinX[b]; if (binMinY[b] < lMinY) lMinY = binMinY[b]; if (binMinZ[b] < lMinZ) lMinZ = binMinZ[b];
          if (binMaxX[b] > lMaxX) lMaxX = binMaxX[b]; if (binMaxY[b] > lMaxY) lMaxY = binMaxY[b]; if (binMaxZ[b] > lMaxZ) lMaxZ = binMaxZ[b];
        }
        const rc = rightCnt[b + 1];
        if (lC > 0 && rc > 0) {
          const cost = lC * boxArea(lMinX, lMinY, lMinZ, lMaxX, lMaxY, lMaxZ) + rc * rightArea[b + 1];
          if (cost < bestCost) {
            bestCost = cost; bestAxis = axis; bestSplit = b + 1; bestScale = scale; bestMin = cMin;
          }
        }
      }
    }
    let mid = start + (count >> 1);
    if (bestAxis >= 0) {
      const cArr = bestAxis === 0 ? centX : bestAxis === 1 ? centY : centZ;
      let i = start, j = end - 1;
      while (i <= j) {
        let b = ((cArr[perm[i]] - bestMin) * bestScale) | 0;
        if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
        if (b < bestSplit) i++;
        else { const tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp; j--; }
      }
      if (i > start && i < end) mid = i;
    }
    return mid;
  }

  function rangeBounds(start, count) {
    let x0 = Infinity, y0 = Infinity, z0 = Infinity, x1 = -Infinity, y1 = -Infinity, z1 = -Infinity;
    for (let i = start, end = start + count; i < end; i++) {
      const id = perm[i];
      if (bMinX[id] < x0) x0 = bMinX[id]; if (bMinY[id] < y0) y0 = bMinY[id]; if (bMinZ[id] < z0) z0 = bMinZ[id];
      if (bMaxX[id] > x1) x1 = bMaxX[id]; if (bMaxY[id] > y1) y1 = bMaxY[id]; if (bMaxZ[id] > z1) z1 = bMaxZ[id];
    }
    return [x0, y0, z0, x1, y1, z1];
  }

  const LEAF_MAX = 4;
  if (totalTris <= LEAF_MAX) {
    nodeCount = 1;
    rawNodes[0] = gMinX; rawNodes[1] = gMinY; rawNodes[2] = gMinZ; rawWords[3] = 0;
    rawNodes[4] = gMaxX; rawNodes[5] = gMaxY; rawNodes[6] = gMaxZ; rawWords[7] = totalTris;
    rawNodes[8] = EMPTY_MIN; rawNodes[9] = EMPTY_MIN; rawNodes[10] = EMPTY_MIN; rawWords[11] = 0;
    rawNodes[12] = EMPTY_MAX; rawNodes[13] = EMPTY_MAX; rawNodes[14] = EMPTY_MAX; rawWords[15] = EMPTY_CNT;
  } else {
    // Iterative stack build: each entry fills an already-allocated internal node.
    const stackNode = new Int32Array(128);
    const stackStart = new Int32Array(128);
    const stackCount = new Int32Array(128);
    const stackDepth = new Int32Array(128);
    let sp = 0;
    nodeCount = 1;
    stackNode[sp] = 0; stackStart[sp] = 0; stackCount[sp] = totalTris; stackDepth[sp] = 0; sp++;
    while (sp > 0) {
      sp--;
      const nIdx = stackNode[sp], start = stackStart[sp], count = stackCount[sp], depth = stackDepth[sp];
      const mid = partition(start, count);
      const lStart = start, lCount = mid - start;
      const rStart = mid, rCount = start + count - mid;
      const lb = rangeBounds(lStart, lCount), rb = rangeBounds(rStart, rCount);
      const off = nIdx * 16;
      rawNodes[off] = lb[0]; rawNodes[off + 1] = lb[1]; rawNodes[off + 2] = lb[2];
      rawNodes[off + 4] = lb[3]; rawNodes[off + 5] = lb[4]; rawNodes[off + 6] = lb[5];
      if (lCount <= LEAF_MAX || depth >= 26) {
        rawWords[off + 3] = lStart;
        rawWords[off + 7] = lCount;
      } else {
        const child = nodeCount++;
        rawWords[off + 3] = child;
        rawWords[off + 7] = 0;
        stackNode[sp] = child; stackStart[sp] = lStart; stackCount[sp] = lCount; stackDepth[sp] = depth + 1; sp++;
      }
      rawNodes[off + 8] = rb[0]; rawNodes[off + 9] = rb[1]; rawNodes[off + 10] = rb[2];
      rawNodes[off + 12] = rb[3]; rawNodes[off + 13] = rb[4]; rawNodes[off + 14] = rb[5];
      if (rCount <= LEAF_MAX || depth >= 26) {
        rawWords[off + 11] = rStart;
        rawWords[off + 15] = rCount;
      } else {
        const child = nodeCount++;
        rawWords[off + 11] = child;
        rawWords[off + 15] = 0;
        stackNode[sp] = child; stackStart[sp] = rStart; stackCount[sp] = rCount; stackDepth[sp] = depth + 1; sp++;
      }
    }
  }

  const triGeom = new Float32Array(totalTris * 12);
  const triGeomWords = new Uint32Array(triGeom.buffer);
  const triShading = new Uint32Array(totalTris * 4);
  for (let i = 0; i < totalTris; i++) {
    const id = perm[i], s3 = id * 3, g = i * 12, sh = i * 4, face = srcFace[id];
    triGeom[g] = srcV0[s3]; triGeom[g + 1] = srcV0[s3 + 1]; triGeom[g + 2] = srcV0[s3 + 2]; triGeomWords[g + 3] = face;
    triGeom[g + 4] = srcE1[s3]; triGeom[g + 5] = srcE1[s3 + 1]; triGeom[g + 6] = srcE1[s3 + 2]; triGeom[g + 7] = 0;
    triGeom[g + 8] = srcE2[s3]; triGeom[g + 9] = srcE2[s3 + 1]; triGeom[g + 10] = srcE2[s3 + 2]; triGeom[g + 11] = 0;
    triShading[sh] = srcNorm[s3]; triShading[sh + 1] = srcNorm[s3 + 1]; triShading[sh + 2] = srcNorm[s3 + 2]; triShading[sh + 3] = face;
  }

  return {
    nodes: rawNodes.slice(0, nodeCount * 16),
    triGeom,
    triShading,
    boundsMin: [gMinX, gMinY, gMinZ],
    boundsMax: [gMaxX, gMaxY, gMaxZ],
    nodeCount,
    triCount: totalTris,
    isClosed: totalTris >= 4 && edgeSum1 === 0 && edgeSum2 === 0 && Math.abs(signedVol6) > 1e-6
  };
}

// --- Float32 -> Float16 encoder for rgba16float HDR environment maps ---
const f32View = new Float32Array(1), u32View = new Uint32Array(f32View.buffer);
function f32ToF16(v) {
  f32View[0] = v;
  const x = u32View[0];
  const sign = (x >>> 16) & 0x8000;
  let exp = ((x >>> 23) & 0xff) - 112;
  let mant = x & 0x007fffff;
  if (exp <= 0) {
    if (exp < -10) return sign;
    mant = (mant | 0x00800000) >>> (1 - exp);
    return sign | ((mant + 0x00001000) >>> 13);
  }
  if (exp === 143) return mant ? (sign | 0x7e00) : (sign | 0x7c00);
  if (exp > 30) return sign | 0x7bff; // clamp finite max to avoid Inf in env map
  const rounded = (exp << 10) + ((mant + 0x00001000) >>> 13);
  return rounded >= 0x7c00 ? (sign | 0x7bff) : (sign | rounded);
}

// --- Radiance HDR (.hdr / .rgbe) decoder ---
function decodeRGBE(bytes) {
  let at = 0;
  const readLine = () => {
    let s = '';
    while (at < bytes.length) {
      const c = bytes[at++];
      if (c === 10) break;
      if (c !== 13) s += String.fromCharCode(c);
    }
    return s;
  };
  const header = readLine();
  if (!header.startsWith('#?')) return null;
  while (at < bytes.length) {
    const line = readLine();
    if (!line.length) break;
  }
  const resLine = readLine();
  const match = /-Y\s+(\d+)\s+\+X\s+(\d+)/.exec(resLine);
  if (!match) return null;
  const height = +match[1], width = +match[2];
  if (!(width > 0 && height > 0 && width <= 8192 && height <= 4096)) return null;
  const rgba = new Float32Array(width * height * 4);
  const scan = new Uint8Array(width * 4);
  for (let y = 0; y < height; y++) {
    if (at + 4 > bytes.length) break;
    const b0 = bytes[at], b1 = bytes[at + 1], b2 = bytes[at + 2], b3 = bytes[at + 3];
    if (b0 === 2 && b1 === 2 && ((b2 << 8) | b3) === width) {
      at += 4;
      for (let ch = 0; ch < 4; ch++) {
        let x = 0;
        while (x < width && at < bytes.length) {
          const code = bytes[at++];
          if (code > 128) {
            const run = code - 128, val = bytes[at++];
            for (let k = 0; k < run && x < width; k++) scan[(x++) * 4 + ch] = val;
          } else {
            for (let k = 0; k < code && x < width && at < bytes.length; k++) scan[(x++) * 4 + ch] = bytes[at++];
          }
        }
      }
    } else {
      scan.set(bytes.subarray(at, at + width * 4));
      at += width * 4;
    }
    const rowOff = y * width * 4;
    for (let x = 0; x < width; x++) {
      const o = x * 4, e = scan[o + 3];
      if (e) {
        const f = Math.pow(2, e - 136);
        rgba[rowOff + o] = Math.min(60000, scan[o] * f);
        rgba[rowOff + o + 1] = Math.min(60000, scan[o + 1] * f);
        rgba[rowOff + o + 2] = Math.min(60000, scan[o + 2] * f);
      }
      rgba[rowOff + o + 3] = 1;
    }
  }
  return {width, height, data: rgba};
}

// --- Fast Binned-SAH Child-Pair TLAS Builder + O(depth) In-Place Refit ---
function buildTLAS(minX, minY, minZ, maxX, maxY, maxZ, count) {
  if (count === 0) {
    return {nodes: new Float32Array(16), order: new Uint32Array(0), nodeCount: 1, parents: new Int32Array(1).fill(-1), childSide: new Uint8Array(1), leafNode: new Int32Array(0), leafSide: new Uint8Array(0)};
  }
  const perm = new Uint32Array(count);
  const cx = new Float32Array(count), cy = new Float32Array(count), cz = new Float32Array(count);
  for (let i = 0; i < count; i++) {
    perm[i] = i;
    cx[i] = (minX[i] + maxX[i]) * 0.5;
    cy[i] = (minY[i] + maxY[i]) * 0.5;
    cz[i] = (minZ[i] + maxZ[i]) * 0.5;
  }
  const BINS = 12;
  const binCount = new Int32Array(BINS);
  const binMinX = new Float32Array(BINS), binMinY = new Float32Array(BINS), binMinZ = new Float32Array(BINS);
  const binMaxX = new Float32Array(BINS), binMaxY = new Float32Array(BINS), binMaxZ = new Float32Array(BINS);
  const rightArea = new Float32Array(BINS), rightCnt = new Int32Array(BINS);

  const maxNodes = Math.max(1, count * 2);
  const nodes = new Float32Array(maxNodes * 16);
  const words = new Uint32Array(nodes.buffer);
  const parents = new Int32Array(maxNodes).fill(-1);
  const childSide = new Uint8Array(maxNodes);
  const leafNode = new Int32Array(count);
  const leafSide = new Uint8Array(count);
  let nodeCount = 0;

  const area = (x0, y0, z0, x1, y1, z1) => (x1 - x0) * (y1 - y0) + (y1 - y0) * (z1 - z0) + (z1 - z0) * (x1 - x0);
  const rangeBox = (s, c) => {
    let x0 = Infinity, y0 = Infinity, z0 = Infinity, x1 = -Infinity, y1 = -Infinity, z1 = -Infinity;
    for (let i = s, e = s + c; i < e; i++) {
      const id = perm[i];
      if (minX[id] < x0) x0 = minX[id]; if (minY[id] < y0) y0 = minY[id]; if (minZ[id] < z0) z0 = minZ[id];
      if (maxX[id] > x1) x1 = maxX[id]; if (maxY[id] > y1) y1 = maxY[id]; if (maxZ[id] > z1) z1 = maxZ[id];
    }
    return [x0, y0, z0, x1, y1, z1];
  };

  if (count === 1) {
    nodeCount = 1;
    nodes[0] = minX[0]; nodes[1] = minY[0]; nodes[2] = minZ[0]; words[3] = 0;
    nodes[4] = maxX[0]; nodes[5] = maxY[0]; nodes[6] = maxZ[0]; words[7] = 1;
    nodes[8] = 1e30; nodes[9] = 1e30; nodes[10] = 1e30; words[11] = 0;
    nodes[12] = -1e30; nodes[13] = -1e30; nodes[14] = -1e30; words[15] = 0xffffffff;
    leafNode[0] = 0; leafSide[0] = 0;
  } else {
    const sNode = new Int32Array(96), sStart = new Int32Array(96), sCnt = new Int32Array(96), sDep = new Int32Array(96);
    let sp = 0;
    nodeCount = 1;
    sNode[sp] = 0; sStart[sp] = 0; sCnt[sp] = count; sDep[sp] = 0; sp++;
    while (sp > 0) {
      sp--;
      const nIdx = sNode[sp], start = sStart[sp], cnt = sCnt[sp], dep = sDep[sp], end = start + cnt;
      let cMinX = Infinity, cMinY = Infinity, cMinZ = Infinity, cMaxX = -Infinity, cMaxY = -Infinity, cMaxZ = -Infinity;
      for (let i = start; i < end; i++) {
        const id = perm[i];
        if (cx[id] < cMinX) cMinX = cx[id]; if (cy[id] < cMinY) cMinY = cy[id]; if (cz[id] < cMinZ) cMinZ = cz[id];
        if (cx[id] > cMaxX) cMaxX = cx[id]; if (cy[id] > cMaxY) cMaxY = cy[id]; if (cz[id] > cMaxZ) cMaxZ = cz[id];
      }
      let bestCost = Infinity, bestAxis = -1, bestSplit = 0, bestScale = 0, bestMin = 0;
      const ex = cMaxX - cMinX, ey = cMaxY - cMinY, ez = cMaxZ - cMinZ;
      for (let axis = 0; axis < 3; axis++) {
        const ext = axis === 0 ? ex : axis === 1 ? ey : ez;
        if (ext <= 1e-12) continue;
        const cMin = axis === 0 ? cMinX : axis === 1 ? cMinY : cMinZ, scale = BINS / ext;
        const cArr = axis === 0 ? cx : axis === 1 ? cy : cz;
        for (let b = 0; b < BINS; b++) {
          binCount[b] = 0;
          binMinX[b] = binMinY[b] = binMinZ[b] = Infinity;
          binMaxX[b] = binMaxY[b] = binMaxZ[b] = -Infinity;
        }
        for (let i = start; i < end; i++) {
          const id = perm[i];
          let b = ((cArr[id] - cMin) * scale) | 0;
          if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
          binCount[b]++;
          if (minX[id] < binMinX[b]) binMinX[b] = minX[id]; if (minY[id] < binMinY[b]) binMinY[b] = minY[id]; if (minZ[id] < binMinZ[b]) binMinZ[b] = minZ[id];
          if (maxX[id] > binMaxX[b]) binMaxX[b] = maxX[id]; if (maxY[id] > binMaxY[b]) binMaxY[b] = maxY[id]; if (maxZ[id] > binMaxZ[b]) binMaxZ[b] = maxZ[id];
        }
        let r0 = Infinity, r1 = Infinity, r2 = Infinity, r3 = -Infinity, r4 = -Infinity, r5 = -Infinity, rC = 0;
        for (let b = BINS - 1; b > 0; b--) {
          rC += binCount[b];
          if (binCount[b] > 0) {
            if (binMinX[b] < r0) r0 = binMinX[b]; if (binMinY[b] < r1) r1 = binMinY[b]; if (binMinZ[b] < r2) r2 = binMinZ[b];
            if (binMaxX[b] > r3) r3 = binMaxX[b]; if (binMaxY[b] > r4) r4 = binMaxY[b]; if (binMaxZ[b] > r5) r5 = binMaxZ[b];
          }
          rightCnt[b] = rC; rightArea[b] = rC > 0 ? area(r0, r1, r2, r3, r4, r5) : 0;
        }
        let l0 = Infinity, l1 = Infinity, l2 = Infinity, l3 = -Infinity, l4 = -Infinity, l5 = -Infinity, lC = 0;
        for (let b = 0; b < BINS - 1; b++) {
          lC += binCount[b];
          if (binCount[b] > 0) {
            if (binMinX[b] < l0) l0 = binMinX[b]; if (binMinY[b] < l1) l1 = binMinY[b]; if (binMinZ[b] < l2) l2 = binMinZ[b];
            if (binMaxX[b] > l3) l3 = binMaxX[b]; if (binMaxY[b] > l4) l4 = binMaxY[b]; if (binMaxZ[b] > l5) l5 = binMaxZ[b];
          }
          const rc = rightCnt[b + 1];
          if (lC > 0 && rc > 0) {
            const cost = lC * area(l0, l1, l2, l3, l4, l5) + rc * rightArea[b + 1];
            if (cost < bestCost) { bestCost = cost; bestAxis = axis; bestSplit = b + 1; bestScale = scale; bestMin = cMin; }
          }
        }
      }
      let mid = start + (cnt >> 1);
      if (bestAxis >= 0) {
        const cArr = bestAxis === 0 ? cx : bestAxis === 1 ? cy : cz;
        let i = start, j = end - 1;
        while (i <= j) {
          let b = ((cArr[perm[i]] - bestMin) * bestScale) | 0;
          if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
          if (b < bestSplit) i++;
          else { const tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp; j--; }
        }
        if (i > start && i < end) mid = i;
      }
      const lStart = start, lCnt = mid - start, rStart = mid, rCnt = end - mid;
      const lb = rangeBox(lStart, lCnt), rb = rangeBox(rStart, rCnt);
      const off = nIdx * 16;
      nodes[off] = lb[0]; nodes[off + 1] = lb[1]; nodes[off + 2] = lb[2];
      nodes[off + 4] = lb[3]; nodes[off + 5] = lb[4]; nodes[off + 6] = lb[5];
      if (lCnt <= 1 || dep >= 22) {
        words[off + 3] = lStart; words[off + 7] = lCnt;
        for (let k = lStart; k < lStart + lCnt; k++) { leafNode[k] = nIdx; leafSide[k] = 0; }
      } else {
        const child = nodeCount++;
        words[off + 3] = child; words[off + 7] = 0;
        parents[child] = nIdx; childSide[child] = 0;
        sNode[sp] = child; sStart[sp] = lStart; sCnt[sp] = lCnt; sDep[sp] = dep + 1; sp++;
      }
      nodes[off + 8] = rb[0]; nodes[off + 9] = rb[1]; nodes[off + 10] = rb[2];
      nodes[off + 12] = rb[3]; nodes[off + 13] = rb[4]; nodes[off + 14] = rb[5];
      if (rCnt <= 1 || dep >= 22) {
        words[off + 11] = rStart; words[off + 15] = rCnt;
        for (let k = rStart; k < rStart + rCnt; k++) { leafNode[k] = nIdx; leafSide[k] = 1; }
      } else {
        const child = nodeCount++;
        words[off + 11] = child; words[off + 15] = 0;
        parents[child] = nIdx; childSide[child] = 1;
        sNode[sp] = child; sStart[sp] = rStart; sCnt[sp] = rCnt; sDep[sp] = dep + 1; sp++;
      }
    }
  }
  return {
    nodes: nodes.subarray(0, nodeCount * 16),
    order: perm,
    nodeCount,
    parents: parents.subarray(0, nodeCount),
    childSide: childSide.subarray(0, nodeCount),
    leafNode,
    leafSide
  };
}

export {buildChildPairBLAS, buildTLAS, decodeRGBE, f32ToF16};

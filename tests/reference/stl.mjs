// Independent scalar oracle for frame_wasm_parse_stl. Frozen from U3bh.
export function convertBinarySTL(buffer) {
  const byteLength = buffer.byteLength;
  if (byteLength < 15) throw new Error('STL file is too short.');
  const source = new DataView(buffer);
  let isBinary = false, triangleCount = 0;
  if (byteLength >= 84) {
    const count = source.getUint32(80, true);
    const expected = 84 + count * 50;
    if (expected === byteLength) { isBinary = true; triangleCount = count; }
    else if (count > 0 && expected < byteLength) {
      const head = new TextDecoder().decode(new Uint8Array(buffer, 0, Math.min(256, byteLength)));
      if (!/^\s*solid\b[\s\S]*\bfacet\b/i.test(head)) { isBinary = true; triangleCount = count; }
    }
  }
  if (!isBinary) {
    // Best-effort ASCII STL parser with identical Z-up -> Y-up mapping [x, z, -y] and exact vertex welding.
    const text = new TextDecoder().decode(buffer);
    const re = /\bvertex\s+([+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?)\s+([+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?)\s+([+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?)/gi;
    const weld = new Map(), verts = [], idxs = [], tri = [];
    let m;
    while ((m = re.exec(text))) {
      const fx = Math.fround(Number(m[1])), fy = Math.fround(Number(m[3])), fz = Math.fround(-Number(m[2]));
      tri.push(fx, fy, fz);
      if (tri.length === 9) {
        if (tri.every(Number.isFinite)) {
          for (let k = 0; k < 9; k += 3) {
            const vx = tri[k] === 0 ? 0 : tri[k], vy = tri[k + 1] === 0 ? 0 : tri[k + 1], vz = tri[k + 2] === 0 ? 0 : tri[k + 2];
            const key = vx + ',' + vy + ',' + vz;
            let id = weld.get(key);
            if (id === undefined) { id = verts.length / 3; verts.push(vx, vy, vz); weld.set(key, id); }
            idxs.push(id);
          }
        }
        tri.length = 0;
      }
    }
    if (!idxs.length) throw new Error('Invalid STL: no valid triangles found.');
    return { vertices: Float32Array.from(verts), indices: Uint32Array.from(idxs), vertexCount: verts.length / 3, triangleCount: idxs.length / 3, backend: 'ascii-stl' };
  }
  if (!triangleCount) throw new Error('STL contains no triangles.');
  const cornerCount = triangleCount * 3;
  if (cornerCount > 0xfffffffe) throw new Error('Too many vertices for Uint32 indices.');
  const positions = new Float32Array(cornerCount * 3);
  const words = new Uint32Array(positions.buffer);
  const indices = new Uint32Array(cornerCount);
  let tableSize = 1;
  while (tableSize < cornerCount * 1.5) tableSize *= 2;
  const table = new Uint32Array(tableSize);
  const mask = tableSize - 1;
  let vertexCount = 0;
  let corner = 0;

  const tx = new Uint32Array(3), ty = new Uint32Array(3), tz = new Uint32Array(3);
  for (let triangle = 0, offset = 96; triangle < triangleCount; triangle++, offset += 50) {
    let valid = true;
    for (let local = 0; local < 3; local++) {
      const p = offset + local * 12;
      let x = source.getUint32(p, true);
      let y = source.getUint32(p + 8, true);
      let z = (source.getUint32(p + 4, true) ^ 0x80000000) >>> 0;
      if (x === 0x80000000) x = 0;
      if (y === 0x80000000) y = 0;
      if (z === 0x80000000) z = 0;
      if ((x & 0x7f800000) === 0x7f800000 || (y & 0x7f800000) === 0x7f800000 || (z & 0x7f800000) === 0x7f800000) {
        valid = false; break;
      }
      tx[local] = x; ty[local] = y; tz[local] = z;
    }
    if (!valid) continue;
    for (let local = 0; local < 3; local++, corner++) {
      const x = tx[local], y = ty[local], z = tz[local];
      let hash = Math.imul(x, 0x8da6b343) ^ Math.imul(y, 0xd8163841) ^ Math.imul(z, 0xcb1ab31f);
      hash = Math.imul(hash ^ (hash >>> 16), 0x85ebca6b);
      let slot = (hash ^ (hash >>> 13)) & mask;
      while (true) {
        const entry = table[slot];
        if (entry === 0) {
          const base = vertexCount * 3;
          words[base] = x;
          words[base + 1] = y;
          words[base + 2] = z;
          indices[corner] = vertexCount;
          table[slot] = ++vertexCount;
          break;
        }
        const index = entry - 1;
        const base = index * 3;
        if (words[base] === x && words[base + 1] === y && words[base + 2] === z) {
          indices[corner] = index;
          break;
        }
        slot = (slot + 1) & mask;
      }
    }
  }
  if (!corner) throw new Error('STL contains no valid triangles.');
  // Compact the final vertex buffer; include this copy in conversion time.
  const vertices = vertexCount === cornerCount ? positions : positions.slice(0, vertexCount * 3);
  const finalIndices = corner === cornerCount ? indices : indices.slice(0, corner);
  return { vertices, indices: finalIndices, vertexCount, triangleCount: corner / 3 };
}

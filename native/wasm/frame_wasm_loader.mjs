// Zero-dependency ESM loader for Frame standalone WASM cores (works in Browser, Web Workers & Node.js).
// Reads TypedArray views directly from WASM linear memory and releases C++ handles deterministically.

export const WasmFormat = Object.freeze({
    HASH: 0,
    STL:  1,
    OBJ:  2,
    GLB:  3,
    STEP: 4,
    PLY:  5,
    VTK:  6,
    THREEMF: 7,
    SVG:  8,
    DXF:  9,
    GLTF: 10,
});

export const WasmBooleanOp = Object.freeze({
    UNION:     0,
    SUBTRACT:  1,
    INTERSECT: 2,
});

export const WasmUvKind = Object.freeze({
    SMART_UNWRAP:    0,
    BOX:             1,
    PLANAR_X:        2,
    PLANAR_Y:        3,
    PLANAR_Z:        4,
    PLANAR_BEST_FIT: 5,
    CYLINDRICAL:     6,
    SPHERICAL:       7,
});

const textDecoder = new TextDecoder('utf-8');
const textEncoder = new TextEncoder();

function createMinimalWasiImports() {
    let memRef = null;
    const setMemory = (m) => { memRef = m; };
    return {
        setMemory,
        imports: {
            env: {
                emscripten_notify_memory_growth() {},
            },
            wasi_snapshot_preview1: {
                fd_close() { return 0; },
                fd_write(_fd, _iovs, _iovsLen, nwrittenPtr) {
                    if (memRef && nwrittenPtr) {
                        new DataView(memRef.buffer).setUint32(nwrittenPtr, 0, true);
                    }
                    return 0;
                },
                fd_seek() { return 0; },
                fd_read() { return 0; },
                environ_sizes_get(countPtr, bufSizePtr) {
                    if (memRef) {
                        const dv = new DataView(memRef.buffer);
                        dv.setUint32(countPtr, 0, true);
                        dv.setUint32(bufSizePtr, 0, true);
                    }
                    return 0;
                },
                environ_get() { return 0; },
                proc_exit(code) { throw new Error(`Frame WASM proc_exit(${code})`); },
                clock_time_get(_id, _prec, outPtr) {
                    if (memRef) {
                        new DataView(memRef.buffer).setBigUint64(outPtr, BigInt(Date.now()) * 1000000n, true);
                    }
                    return 0;
                },
            },
        },
    };
}

export async function loadFrameWasm(wasmSource) {
    const mod = wasmSource instanceof WebAssembly.Module
        ? wasmSource
        : await WebAssembly.compile(wasmSource);

    const wasi = createMinimalWasiImports();
    const inst = await WebAssembly.instantiate(mod, wasi.imports);
    const ex = inst.exports;
    const mem = ex.memory;
    wasi.setMemory(mem);

    // Initialize standalone WASM reactor runtime (C++ global constructors) if present.
    if (typeof ex._initialize === 'function') {
        ex._initialize();
    }

    const u8  = () => new Uint8Array(mem.buffer);
    const u16 = () => new Uint16Array(mem.buffer);
    const u32 = () => new Uint32Array(mem.buffer);
    const f32 = () => new Float32Array(mem.buffer);
    const f64 = () => new Float64Array(mem.buffer);
    const dv  = () => new DataView(mem.buffer);

    function lastError() {
        const len = ex.frame_wasm_last_error_len();
        if (!len) return 'Unknown WASM error';
        const ptr = ex.frame_wasm_last_error_ptr();
        return textDecoder.decode(new Uint8Array(mem.buffer, ptr, len));
    }

    function allocBytes(arr) {
        const src = arr instanceof Uint8Array ? arr : new Uint8Array(arr.buffer, arr.byteOffset, arr.byteLength);
        const ptr = ex.frame_wasm_alloc(src.byteLength);
        if (!ptr) throw new Error('WASM OOM');
        u8().set(src, ptr);
        return ptr;
    }

    function readMeshFromHeaderPtr(hdrPtr) {
        const view = dv();
        const vertexCount     = view.getUint32(hdrPtr + 0, true);
        const triCount        = view.getUint32(hdrPtr + 4, true);
        const posPtr          = view.getUint32(hdrPtr + 8, true);
        const normPtr         = view.getUint32(hdrPtr + 12, true);
        const uvPtr           = view.getUint32(hdrPtr + 16, true);
        const idxPtr          = view.getUint32(hdrPtr + 20, true);
        const triEdgeFlagsPtr = view.getUint32(hdrPtr + 24, true);
        const triCellIdsPtr   = view.getUint32(hdrPtr + 28, true);
        const triMatIdsPtr    = view.getUint32(hdrPtr + 32, true);
        const flags           = view.getUint32(hdrPtr + 36, true);
        const boundsMin       = [view.getFloat32(hdrPtr + 40, true), view.getFloat32(hdrPtr + 44, true), view.getFloat32(hdrPtr + 48, true)];
        const boundsMax       = [view.getFloat32(hdrPtr + 52, true), view.getFloat32(hdrPtr + 56, true), view.getFloat32(hdrPtr + 60, true)];
        const signedVolume    = view.getFloat64(hdrPtr + 64, true);

        const positions    = posPtr  ? new Float32Array(mem.buffer, posPtr, vertexCount * 3).slice() : new Float32Array(0);
        const normals      = normPtr ? new Float32Array(mem.buffer, normPtr, vertexCount * 3).slice() : new Float32Array(0);
        const uvs          = uvPtr   ? new Float32Array(mem.buffer, uvPtr, vertexCount * 2).slice() : null;
        const indices      = idxPtr  ? new Uint32Array(mem.buffer, idxPtr, triCount * 3).slice() : new Uint32Array(0);
        const triEdgeFlags = triEdgeFlagsPtr ? new Uint8Array(mem.buffer, triEdgeFlagsPtr, triCount).slice() : null;
        const triCellIds   = triCellIdsPtr ? new Uint32Array(mem.buffer, triCellIdsPtr, triCount).slice() : null;
        const triMatIds    = triMatIdsPtr ? new Uint16Array(mem.buffer, triMatIdsPtr, triCount).slice() : null;

        return {
            vertexCount,
            triCount,
            positions,
            normals,
            uvs,
            indices,
            triEdgeFlags,
            triCellIds,
            triMatIds,
            hasAuthoredUv: (flags & 1) !== 0,
            boundsMin,
            boundsMax,
            signedVolume,
        };
    }

    function takeMeshHandle(handle) {
        if (!handle) throw new Error(lastError());
        try {
            const hdrPtr = ex.frame_wasm_mesh_header(handle);
            if (!hdrPtr) throw new Error('Invalid mesh header pointer');
            return readMeshFromHeaderPtr(hdrPtr);
        } finally {
            ex.frame_wasm_mesh_free(handle);
        }
    }

    function takeBytesHandle(handle) {
        if (!handle) throw new Error(lastError());
        try {
            const len = ex.frame_wasm_bytes_len(handle);
            const ptr = ex.frame_wasm_bytes_ptr(handle);
            return (ptr && len) ? new Uint8Array(mem.buffer, ptr, len).slice() : new Uint8Array(0);
        } finally {
            ex.frame_wasm_bytes_free(handle);
        }
    }

    function takeRmfPlanHandle(handle) {
        if (!handle) throw new Error(lastError());
        try {
            const p = ex.frame_wasm_rmf_plan_header(handle);
            if (!p) throw new Error('Invalid RMF plan header pointer');
            const view = dv();
            const mode              = view.getUint32(p + 0, true);
            const effectiveSubdiv   = view.getUint32(p + 4, true);
            const lodScale          = view.getFloat32(p + 8, true);
            const edgeCount         = view.getUint32(p + 12, true);
            const cellCount         = view.getUint32(p + 16, true);
            const aliasCount        = view.getUint32(p + 20, true);
            const triCount          = view.getUint32(p + 24, true);
            const cageVertsCount    = view.getUint32(p + 28, true);
            const cageVertsPtr      = view.getUint32(p + 32, true);
            const cageEdgesPtr      = view.getUint32(p + 36, true);
            const cellDefsPtr       = view.getUint32(p + 40, true);
            const aliasTasksPtr     = view.getUint32(p + 44, true);
            const aliasUvsPtr       = view.getUint32(p + 48, true);
            const aliasEdgeFlagsPtr = view.getUint32(p + 52, true);
            const indicesPtr        = view.getUint32(p + 56, true);
            const triCellIdsPtr     = view.getUint32(p + 60, true);
            const triEdgeFlagsPtr   = view.getUint32(p + 64, true);

            return {
                mode: mode === 1 ? 'organic' : 'cad',
                effectiveSubdiv,
                lodScale,
                edgeCount,
                cellCount,
                aliasCount,
                triCount,
                cageVerts:      cageVertsPtr      ? new Float32Array(mem.buffer, cageVertsPtr, cageVertsCount * 4).slice() : new Float32Array(0),
                cageEdges:      cageEdgesPtr      ? new Float32Array(mem.buffer, cageEdgesPtr, edgeCount * 8).slice() : new Float32Array(0),
                cellDefs:       cellDefsPtr       ? new Uint32Array(mem.buffer, cellDefsPtr, cellCount * 8).slice() : new Uint32Array(0),
                aliasTasks:     aliasTasksPtr     ? new Uint32Array(mem.buffer, aliasTasksPtr, aliasCount * 4).slice() : new Uint32Array(0),
                aliasUvs:       aliasUvsPtr       ? new Float32Array(mem.buffer, aliasUvsPtr, aliasCount * 2).slice() : new Float32Array(0),
                aliasEdgeFlags: aliasEdgeFlagsPtr ? new Uint32Array(mem.buffer, aliasEdgeFlagsPtr, aliasCount).slice() : new Uint32Array(0),
                indices:        indicesPtr        ? new Uint32Array(mem.buffer, indicesPtr, triCount * 3).slice() : new Uint32Array(0),
                triCellIds:     triCellIdsPtr     ? new Uint32Array(mem.buffer, triCellIdsPtr, triCount).slice() : new Uint32Array(0),
                triEdgeFlags:   triEdgeFlagsPtr   ? new Uint8Array(mem.buffer, triEdgeFlagsPtr, triCount).slice() : new Uint8Array(0),
            };
        } finally {
            ex.frame_wasm_rmf_plan_free(handle);
        }
    }

    const api = {
        exports: ex,
        memory: mem,
        hasIo: typeof ex.frame_wasm_io_convert === 'function',
        abiVersion: () => ex.frame_wasm_abi_version(),

        boolean(meshA, meshB, op = WasmBooleanOp.SUBTRACT, opts = {}) {
            const pA = allocBytes(meshA.positions);
            const iA = allocBytes(meshA.indices);
            const xA = meshA.matrix ? allocBytes(new Float64Array(meshA.matrix)) : 0;
            const pB = allocBytes(meshB.positions);
            const iB = allocBytes(meshB.indices);
            const xB = meshB.matrix ? allocBytes(new Float64Array(meshB.matrix)) : 0;
            try {
                const h = ex.frame_wasm_boolean(
                    pA, meshA.positions.length / 3, iA, meshA.indices.length, xA,
                    pB, meshB.positions.length / 3, iB, meshB.indices.length, xB,
                    op, opts.creaseAngleDeg ?? 44.0
                );
                return takeMeshHandle(h);
            } finally {
                ex.frame_wasm_free(pA); ex.frame_wasm_free(iA); if (xA) ex.frame_wasm_free(xA);
                ex.frame_wasm_free(pB); ex.frame_wasm_free(iB); if (xB) ex.frame_wasm_free(xB);
            }
        },

        unite(operands, opts = {}) {
            const allocs = [];
            const descBytes = operands.length * 24;
            const descPtr = ex.frame_wasm_alloc(descBytes);
            allocs.push(descPtr);
            try {
                for (let k = 0; k < operands.length; ++k) {
                    const op = operands[k];
                    const posPtr = allocBytes(op.positions); allocs.push(posPtr);
                    const idxPtr = allocBytes(op.indices);   allocs.push(idxPtr);
                    const xfPtr  = op.matrix ? allocBytes(new Float64Array(op.matrix)) : 0;
                    if (xfPtr) allocs.push(xfPtr);
                    // Re-fetch DataView after allocations in case WASM memory grew!
                    const view = dv();
                    const base = descPtr + k * 24;
                    view.setUint32(base + 0,  posPtr, true);
                    view.setUint32(base + 4,  op.positions.length / 3, true);
                    view.setUint32(base + 8,  idxPtr, true);
                    view.setUint32(base + 12, op.indices.length / 3, true);
                    view.setUint32(base + 16, xfPtr, true);
                    view.setUint32(base + 20, op.baseMatId ?? 0xFFFFFFFF, true);
                }
                const h = ex.frame_wasm_unite(
                    descPtr, operands.length,
                    opts.resolution ?? 64,
                    opts.smoothing ?? 0.0,
                    opts.optimize ?? 0,
                    opts.fast === false ? 0 : 1
                );
                return takeMeshHandle(h);
            } finally {
                for (const p of allocs) ex.frame_wasm_free(p);
            }
        },

        retopoQem(mesh, opts = {}) {
            const p = allocBytes(mesh.positions);
            const i = allocBytes(mesh.indices);
            const sel = opts.selectedFaces?.length ? allocBytes(new Uint32Array(opts.selectedFaces)) : 0;
            try {
                const flags = ((opts.preserveHardEdges ?? true) ? 1 : 0) | ((opts.preserveBoundary ?? true) ? 2 : 0);
                const h = ex.frame_wasm_retopo_qem(
                    p, mesh.positions.length / 3, i, mesh.indices.length,
                    sel, opts.selectedFaces?.length ?? 0,
                    opts.targetTriangles ?? 0,
                    opts.targetRatio ?? 0.5,
                    opts.curvatureWeight ?? 2.0,
                    opts.maxDeviation ?? 0.0,
                    opts.smoothRadius ?? 0.0,
                    opts.creaseAngleDeg ?? 44.0,
                    flags,
                    opts.smoothIterations ?? 0
                );
                return takeMeshHandle(h);
            } finally {
                ex.frame_wasm_free(p); ex.frame_wasm_free(i); if (sel) ex.frame_wasm_free(sel);
            }
        },

        isotropicRemesh(mesh, opts = {}) {
            const p = allocBytes(mesh.positions);
            const i = allocBytes(mesh.indices);
            try {
                const h = ex.frame_wasm_isotropic_remesh(
                    p, mesh.positions.length / 3, i, mesh.indices.length,
                    opts.targetEdgeLength ?? 0.1,
                    opts.iterations ?? 3,
                    opts.creaseAngleDeg ?? 44.0,
                    (opts.preserveHardEdges ?? true) ? 1 : 0
                );
                return takeMeshHandle(h);
            } finally {
                ex.frame_wasm_free(p); ex.frame_wasm_free(i);
            }
        },

        subdivide(mesh, opts = {}) {
            const p = allocBytes(mesh.positions);
            const i = allocBytes(mesh.indices);
            try {
                const h = ex.frame_wasm_subdivide(
                    p, mesh.positions.length / 3, i, mesh.indices.length,
                    opts.levels ?? 1, opts.smoothLoop ? 1 : 0, opts.creaseAngleDeg ?? 44.0
                );
                return takeMeshHandle(h);
            } finally {
                ex.frame_wasm_free(p); ex.frame_wasm_free(i);
            }
        },

        taubinSmooth(mesh, opts = {}) {
            const p = allocBytes(mesh.positions);
            const i = allocBytes(mesh.indices);
            try {
                const h = ex.frame_wasm_taubin_smooth(
                    p, mesh.positions.length / 3, i, mesh.indices.length,
                    opts.iterations ?? 3, opts.lambda ?? 0.45, opts.mu ?? -0.47,
                    (opts.preserveBoundary ?? true) ? 1 : 0, opts.creaseAngleDeg ?? 44.0
                );
                return takeMeshHandle(h);
            } finally {
                ex.frame_wasm_free(p); ex.frame_wasm_free(i);
            }
        },

        planeSlice(mesh, point, normal, opts = {}) {
            const p = allocBytes(mesh.positions);
            const i = allocBytes(mesh.indices);
            try {
                const h = ex.frame_wasm_plane_slice(
                    p, mesh.positions.length / 3, i, mesh.indices.length,
                    point[0], point[1], point[2], normal[0], normal[1], normal[2],
                    (opts.discardNegativeHalf ?? true) ? 1 : 0,
                    (opts.capCut ?? true) ? 1 : 0,
                    opts.creaseAngleDeg ?? 44.0
                );
                return takeMeshHandle(h);
            } finally {
                ex.frame_wasm_free(p); ex.frame_wasm_free(i);
            }
        },

        evalSplinePatch(spl1Bytes, opts = {}) {
            const ptr = allocBytes(spl1Bytes);
            try {
                const mode = opts.mode === 'organic' ? 1 : 0;
                const h = ex.frame_wasm_spline_patch_eval(ptr, spl1Bytes.byteLength, mode, opts.subdiv ?? 6, opts.lodScale ?? 1.0);
                return takeMeshHandle(h);
            } finally {
                ex.frame_wasm_free(ptr);
            }
        },

        buildRmfRibbonPlan(spl1Bytes, opts = {}) {
            const ptr = allocBytes(spl1Bytes);
            try {
                const mode = opts.mode === 'organic' ? 1 : 0;
                const h = ex.frame_wasm_spline_patch_rmf_plan(ptr, spl1Bytes.byteLength, mode, opts.subdiv ?? 6, opts.lodScale ?? 1.0);
                return takeRmfPlanHandle(h);
            } finally {
                ex.frame_wasm_free(ptr);
            }
        },

        generateParamSolid(spl1Bytes, mmToSceneScale = 0.001) {
            const ptr = allocBytes(spl1Bytes);
            try {
                const h = ex.frame_wasm_param_solid_from_spl1(ptr, spl1Bytes.byteLength, mmToSceneScale);
                return takeMeshHandle(h);
            } finally {
                ex.frame_wasm_free(ptr);
            }
        },

        projectUv(mesh, opts = {}) {
            const p = allocBytes(mesh.positions);
            const i = allocBytes(mesh.indices);
            try {
                const h = ex.frame_wasm_uv_project(
                    p, mesh.positions.length / 3, i, mesh.indices.length,
                    opts.kind ?? WasmUvKind.SMART_UNWRAP,
                    opts.angleLimitDeg ?? 62.0,
                    opts.margin ?? 0.012,
                    opts.creaseAngleDeg ?? 44.0
                );
                return takeMeshHandle(h);
            } finally {
                ex.frame_wasm_free(p); ex.frame_wasm_free(i);
            }
        },

        generatePlant(opts = {}) {
            const h = ex.frame_wasm_procedural_plant(
                opts.preset ?? 2,
                opts.seed ?? 29,
                opts.dayOfYear ?? 172,
                opts.growth ?? 100,
                opts.density ?? 88,
                opts.heightMm ?? 10000,
                opts.unitScale ?? 0.001
            );
            return takeMeshHandle(h);
        },

        generatePlantTexturePng(preset = 2, isFoliage = false, dayOfYear = 172) {
            const h = ex.frame_wasm_plant_texture_png(preset, isFoliage ? 1 : 0, dayOfYear);
            return takeBytesHandle(h);
        },

        makePlantWeb(p, withPreview = false) {
            const presets = ['bush','spruce','oak','poplar','pine','birch','palm','willow','fern','shrub','grass','tall-grass','daisy','poppy','lavender','iris'];
            const presetIdx = typeof p.form === 'number' ? p.form : presets.indexOf(p.form);
            if (presetIdx < 0) return null;
            let h = 0;
            try {
                h = ex.frame_wasm_plant_build_web(
                    presetIdx >>> 0,
                    (p.seed ?? 29) >>> 0,
                    Math.max(1, Math.round(p.trunks ?? 1)) >>> 0,
                    withPreview ? 1 : 0,
                    (p.height ?? 10) * 1000,
                    p.spread ?? 86,
                    p.habit ?? 0,
                    p.branching ?? 76,
                    p.kink ?? 61,
                    p.thickness ?? 74,
                    p.growth ?? 100,
                    p.day ?? 172,
                    p.twigThickness ?? 43,
                    p.density ?? 88,
                    p.thinness ?? 40,
                    1.0
                );
                if (!h) throw new Error(lastError());
                const hp = ex.frame_wasm_plant_web_header(h);
                if (!hp) throw new Error('Invalid WASM plant header');
                const view = dv();
                const vc = view.getUint32(hp + 0, true);
                const tc = view.getUint32(hp + 4, true);
                const wood = view.getUint32(hp + 8, true);
                const pfc = view.getUint32(hp + 12, true);
                const fl = view.getUint32(hp + 16, true);
                const vp = view.getUint32(hp + 20, true);
                const ip = view.getUint32(hp + 24, true);
                const up = view.getUint32(hp + 28, true);
                const pp = view.getUint32(hp + 32, true);
                const diameter = view.getFloat64(hp + 40, true);
                if (fl & 1) {
                    return {
                        nativeExact: true,
                        vertexCount: 0,
                        triangleCount: 0,
                        vertices: new Float32Array(0),
                        indices: new Uint32Array(0),
                        uv: new Float32Array(0),
                        ranges: [],
                    };
                }
                return {
                    vertices: vp && vc ? new Float32Array(mem.buffer, vp, vc * 3).slice() : new Float32Array(0),
                    indices: ip && tc ? new Uint32Array(mem.buffer, ip, tc * 3).slice() : new Uint32Array(0),
                    uv: up && tc ? new Float32Array(mem.buffer, up, tc * 6).slice() : new Float32Array(0),
                    nativeExact: true,
                    preview: (fl & 2) ? (pp && pfc ? new Float32Array(mem.buffer, pp, pfc).slice() : new Float32Array(0)) : null,
                    diameter,
                    vertexCount: vc,
                    triangleCount: tc,
                    baseMaterial: wood ? 0 : 1,
                    ranges: [
                        { start: 0, count: wood, material: 0 },
                        { start: wood, count: tc - wood, material: 1 },
                    ],
                };
            } finally {
                if (h) ex.frame_wasm_plant_web_free(h);
            }
        },

        plantBarkPixels() {
            const raw = takeBytesHandle(ex.frame_wasm_plant_bark_pixels());
            const plane = 192 * 192 * 4;
            return {
                color: raw.slice(0, plane),
                normal: raw.slice(plane, plane * 2),
            };
        },

        convertFormat(srcFormat, bytes, dstFormat, mmToSceneScale = 0.001) {
            if (!api.hasIo) throw new Error('WASM binary built without I/O module');
            const ptr = allocBytes(bytes);
            try {
                const h = ex.frame_wasm_io_convert(srcFormat, ptr, bytes.byteLength, dstFormat, mmToSceneScale);
                return takeBytesHandle(h);
            } finally {
                ex.frame_wasm_free(ptr);
            }
        },

        importFlatScene(srcFormat, bytes, mmToSceneScale = 0.001) {
            if (!api.hasIo) throw new Error('WASM binary built without I/O module');
            const ptr = allocBytes(bytes);
            let sceneHandle = 0;
            try {
                sceneHandle = ex.frame_wasm_io_import_flat(srcFormat, ptr, bytes.byteLength, mmToSceneScale);
                if (!sceneHandle) throw new Error(lastError());
                const hp = ex.frame_wasm_flat_scene_header(sceneHandle);
                const view = dv();
                const entityCount       = view.getUint32(hp + 0, true);
                const meshCount         = view.getUint32(hp + 4, true);
                const materialCount     = view.getUint32(hp + 8, true);
                const assetCount        = view.getUint32(hp + 12, true);
                const evaluatedSplines  = view.getUint32(hp + 16, true);
                const importedFaceMasks = view.getUint32(hp + 20, true);
                const boundsMin = [view.getFloat32(hp + 24, true), view.getFloat32(hp + 28, true), view.getFloat32(hp + 32, true)];
                const boundsMax = [view.getFloat32(hp + 36, true), view.getFloat32(hp + 40, true), view.getFloat32(hp + 44, true)];
                const meshes = [];
                for (let m = 0; m < meshCount; ++m) {
                    const mp = ex.frame_wasm_flat_scene_mesh(sceneHandle, m);
                    meshes.push(readMeshFromHeaderPtr(mp));
                }
                return { entityCount, meshCount, materialCount, assetCount, evaluatedSplines, importedFaceMasks, boundsMin, boundsMax, meshes };
            } finally {
                ex.frame_wasm_free(ptr);
                if (sceneHandle) ex.frame_wasm_flat_scene_free(sceneHandle);
            }
        },

        hashToShareUrl(hashBytes) {
            if (!api.hasIo) throw new Error('WASM binary built without I/O module');
            const ptr = allocBytes(hashBytes);
            try {
                const h = ex.frame_wasm_hash_to_share_url(ptr, hashBytes.byteLength);
                return textDecoder.decode(takeBytesHandle(h));
            } finally {
                ex.frame_wasm_free(ptr);
            }
        },

        shareUrlToHash(url) {
            if (!api.hasIo) throw new Error('WASM binary built without I/O module');
            const bytes = textEncoder.encode(url);
            const ptr = allocBytes(bytes);
            try {
                const h = ex.frame_wasm_share_url_to_hash(ptr, bytes.byteLength);
                return takeBytesHandle(h);
            } finally {
                ex.frame_wasm_free(ptr);
            }
        },

        gzipCompress(bytes) {
            const ptr = allocBytes(bytes);
            try {
                return takeBytesHandle(ex.frame_wasm_gzip_compress(ptr, bytes.byteLength));
            } finally {
                ex.frame_wasm_free(ptr);
            }
        },

        gzipDecompress(bytes, maxDecoded = 0) {
            const ptr = allocBytes(bytes);
            try {
                return takeBytesHandle(ex.frame_wasm_gzip_decompress(ptr, bytes.byteLength, maxDecoded >>> 0));
            } finally {
                ex.frame_wasm_free(ptr);
            }
        },

        hashPreparePredict(rawBytes, recordType) {
            const ptr = allocBytes(rawBytes);
            try {
                return takeBytesHandle(ex.frame_wasm_hash_prepare_predict(ptr, rawBytes.byteLength, recordType));
            } finally {
                ex.frame_wasm_free(ptr);
            }
        },

        hashRestorePredict(encBytes, recordType, options = null) {
            const ptr = allocBytes(encBytes);
            const outMaxPtr = options?.trackMax ? ex.frame_wasm_alloc(8) : 0;
            try {
                const valFlags = (options?.checkFinite ? 1 : 0)
                    | (options?.trackMax ? 2 : 0)
                    | (options?.maxExclusive !== undefined ? 4 : 0);
                const maxExcl = options?.maxExclusive !== undefined ? (options.maxExclusive >>> 0) : 0;
                const h = ex.frame_wasm_hash_restore_predict(ptr, encBytes.byteLength, recordType, valFlags, maxExcl, outMaxPtr);
                const out = takeBytesHandle(h);
                if (outMaxPtr && options) options.max = Number(dv().getBigInt64(outMaxPtr, true));
                return out;
            } finally {
                ex.frame_wasm_free(ptr);
                if (outMaxPtr) ex.frame_wasm_free(outMaxPtr);
            }
        },

        hashDecodeBlock(packedBytes, recordType, encodingFlags, maxDecoded = 0, options = null) {
            const ptr = allocBytes(packedBytes);
            const outMaxPtr = options?.trackMax ? ex.frame_wasm_alloc(8) : 0;
            try {
                const valFlags = (options?.checkFinite ? 1 : 0)
                    | (options?.trackMax ? 2 : 0)
                    | (options?.maxExclusive !== undefined ? 4 : 0);
                const maxExcl = options?.maxExclusive !== undefined ? (options.maxExclusive >>> 0) : 0;
                const lim = Number.isFinite(maxDecoded) && maxDecoded > 0 ? Math.min(0xFFFFFFFF, maxDecoded) >>> 0 : 0;
                const h = ex.frame_wasm_hash_decode_block(ptr, packedBytes.byteLength, recordType, encodingFlags, lim, valFlags, maxExcl, outMaxPtr);
                const out = takeBytesHandle(h);
                if (outMaxPtr && options) options.max = Number(dv().getBigInt64(outMaxPtr, true));
                return out;
            } finally {
                ex.frame_wasm_free(ptr);
                if (outMaxPtr) ex.frame_wasm_free(outMaxPtr);
            }
        },

        hashEncodeBlock(rawBytes, recordType) {
            const ptr = allocBytes(rawBytes);
            const outFlagsPtr = ex.frame_wasm_alloc(4);
            try {
                const h = ex.frame_wasm_hash_encode_block(ptr, rawBytes.byteLength, recordType, outFlagsPtr);
                const bytes = takeBytesHandle(h);
                const flags = dv().getUint32(outFlagsPtr, true);
                return { bytes, storedBytes: bytes.byteLength, flags };
            } finally {
                ex.frame_wasm_free(ptr);
                ex.frame_wasm_free(outFlagsPtr);
            }
        },

        // --- Web Engine Accelerators ---
        buildChildPairBLAS(positions, packedNormalsList, renderIndicesList, partFaceStarts, partCounts) {
            const pCount = partCounts.length;
            let totalPack = 0, totalIdx = 0;
            for (let i = 0; i < pCount; ++i) { totalPack += packedNormalsList[i].length; totalIdx += renderIndicesList[i].length; }
            const posPtr = allocBytes(positions);
            const packPtr = ex.frame_wasm_alloc(Math.max(4, totalPack * 4));
            const idxPtr = ex.frame_wasm_alloc(Math.max(4, totalIdx * 4));
            const meta = new Uint32Array(pCount * 4);
            let po = 0, io = 0;
            for (let i = 0; i < pCount; ++i) {
                const pk = packedNormalsList[i], ri = renderIndicesList[i];
                if (pk.length) new Uint32Array(mem.buffer, packPtr + po * 4, pk.length).set(pk);
                if (ri.length) new Uint32Array(mem.buffer, idxPtr + io * 4, ri.length).set(ri);
                meta[i * 4] = po; meta[i * 4 + 1] = io; meta[i * 4 + 2] = partFaceStarts[i] >>> 0; meta[i * 4 + 3] = partCounts[i] >>> 0;
                po += pk.length; io += ri.length;
            }
            const metaPtr = allocBytes(meta);
            let h = 0;
            try {
                h = ex.frame_wasm_bvh_build_blas(posPtr, positions.length, packPtr, totalPack, idxPtr, totalIdx, metaPtr, pCount);
                if (!h) throw new Error(lastError());
                const hp = ex.frame_wasm_bvh_blas_header(h);
                const view = dv();
                const nodeCount = view.getUint32(hp + 0, true);
                const triCount = view.getUint32(hp + 4, true);
                const isClosed = view.getUint32(hp + 8, true) !== 0;
                const nodesPtr = view.getUint32(hp + 12, true);
                const triGeomPtr = view.getUint32(hp + 16, true);
                const triShadingPtr = view.getUint32(hp + 20, true);
                return {
                    nodes: new Float32Array(mem.buffer, nodesPtr, nodeCount * 16).slice(),
                    triGeom: new Float32Array(mem.buffer, triGeomPtr, Math.max(1, triCount) * 12).slice(),
                    triShading: new Uint32Array(mem.buffer, triShadingPtr, Math.max(1, triCount) * 4).slice(),
                    boundsMin: [view.getFloat32(hp + 24, true), view.getFloat32(hp + 28, true), view.getFloat32(hp + 32, true)],
                    boundsMax: [view.getFloat32(hp + 36, true), view.getFloat32(hp + 40, true), view.getFloat32(hp + 44, true)],
                    nodeCount, triCount, isClosed,
                };
            } finally {
                if (h) ex.frame_wasm_bvh_blas_free(h);
                ex.frame_wasm_free(posPtr); ex.frame_wasm_free(packPtr); ex.frame_wasm_free(idxPtr); ex.frame_wasm_free(metaPtr);
            }
        },

        buildTLAS(minX, minY, minZ, maxX, maxY, maxZ, count) {
            const n = count >>> 0;
            const p0 = n ? allocBytes(minX.subarray(0, n)) : 0;
            const p1 = n ? allocBytes(minY.subarray(0, n)) : 0;
            const p2 = n ? allocBytes(minZ.subarray(0, n)) : 0;
            const p3 = n ? allocBytes(maxX.subarray(0, n)) : 0;
            const p4 = n ? allocBytes(maxY.subarray(0, n)) : 0;
            const p5 = n ? allocBytes(maxZ.subarray(0, n)) : 0;
            let h = 0;
            try {
                h = ex.frame_wasm_bvh_build_tlas(p0, p1, p2, p3, p4, p5, n);
                if (!h) throw new Error(lastError());
                const hp = ex.frame_wasm_bvh_tlas_header(h);
                const view = dv();
                const nodeCount = view.getUint32(hp + 0, true);
                const cnt = view.getUint32(hp + 4, true);
                const nodesPtr = view.getUint32(hp + 8, true);
                const orderPtr = view.getUint32(hp + 12, true);
                const parentsPtr = view.getUint32(hp + 16, true);
                const childSidePtr = view.getUint32(hp + 20, true);
                const leafNodePtr = view.getUint32(hp + 24, true);
                const leafSidePtr = view.getUint32(hp + 28, true);
                return {
                    nodes: new Float32Array(mem.buffer, nodesPtr, nodeCount * 16).slice(),
                    order: orderPtr && cnt ? new Uint32Array(mem.buffer, orderPtr, cnt).slice() : new Uint32Array(0),
                    nodeCount,
                    parents: new Int32Array(mem.buffer, parentsPtr, nodeCount).slice(),
                    childSide: new Uint8Array(mem.buffer, childSidePtr, nodeCount).slice(),
                    leafNode: leafNodePtr && cnt ? new Int32Array(mem.buffer, leafNodePtr, cnt).slice() : new Int32Array(0),
                    leafSide: leafSidePtr && cnt ? new Uint8Array(mem.buffer, leafSidePtr, cnt).slice() : new Uint8Array(0),
                };
            } finally {
                if (h) ex.frame_wasm_bvh_tlas_free(h);
                if (p0) ex.frame_wasm_free(p0); if (p1) ex.frame_wasm_free(p1); if (p2) ex.frame_wasm_free(p2);
                if (p3) ex.frame_wasm_free(p3); if (p4) ex.frame_wasm_free(p4); if (p5) ex.frame_wasm_free(p5);
            }
        },

        decodeRGBE(bytes) {
            const p = allocBytes(bytes);
            try {
                const raw = takeBytesHandle(ex.frame_wasm_decode_rgbe(p, bytes.byteLength));
                const view = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                const width = view.getUint32(0, true), height = view.getUint32(4, true);
                return { width, height, data: new Float32Array(raw.buffer, raw.byteOffset + 8, width * height * 4).slice() };
            } finally {
                ex.frame_wasm_free(p);
            }
        },

        packEnvF16Cdf(rgbaF32, width, height) {
            const p = allocBytes(rgbaF32);
            try {
                const raw = takeBytesHandle(ex.frame_wasm_env_pack_f16_cdf(p, width >>> 0, height >>> 0));
                const view = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                const totalWeight = view.getFloat64(0, true);
                const halfBytes = width * height * 8;
                const half = new Uint16Array(raw.buffer, raw.byteOffset + 8, width * height * 4).slice();
                const cdfFloats = (raw.byteLength - 8 - halfBytes) / 4;
                const cdf = new Float32Array(raw.buffer, raw.byteOffset + 8 + halfBytes, cdfFloats).slice();
                return { totalWeight, half, cdf };
            } finally {
                ex.frame_wasm_free(p);
            }
        },

        splinePhysicsStep(st, params) {
            const vC = st.vCount, eC = st.eCount, bC = st.bendRestLen.length, aC = st.adjData.length;
            const cols = params.colliders || [];
            const colArr = new Float64Array(cols.length * 8);
            for (let i = 0; i < cols.length; ++i) {
                const c = cols[i], o = i * 8;
                if (c.type === 'sphere') { colArr[o] = 0; colArr[o+1] = c.center[0]; colArr[o+2] = c.center[1]; colArr[o+3] = c.center[2]; colArr[o+7] = c.radius; }
                else { colArr[o] = 1; colArr[o+1] = c.a[0]; colArr[o+2] = c.a[1]; colArr[o+3] = c.a[2]; colArr[o+4] = c.b[0]; colArr[o+5] = c.b[1]; colArr[o+6] = c.b[2]; colArr[o+7] = c.radius; }
            }
            const a8 = (n) => (n + 7) & ~7;
            let off = 176;
            const oPos = off; off += a8(vC * 24);
            const oPrev = off; off += a8(vC * 24);
            const oVel = off; off += a8(vC * 24);
            const oRest = off; off += a8(vC * 24);
            const oTarg = off; off += a8(vC * 24);
            const oInvM = off; off += a8(vC * 8);
            const oEdges = off; off += a8(eC * 8);
            const oRestL = off; off += a8(eC * 8);
            const oRestH = off; off += a8(eC * 48);
            const oBends = off; off += a8(bC * 8);
            const oBendL = off; off += a8(bC * 8);
            const oAdjOff = off; off += a8((vC + 1) * 4);
            const oAdjDat = off; off += a8(aC * 4);
            const oStars = off; off += a8(vC * 8);
            const oCols = off; off += a8(colArr.byteLength);
            const oOutPos = off; off += a8(vC * 12);
            const oOutH = off; off += a8(eC * 24);
            const oStats = off; off += 16;

            const base = ex.frame_wasm_alloc(off);
            if (!base) throw new Error('WASM OOM');
            try {
                const buf = mem.buffer;
                new Float64Array(buf, base + oPos, vC * 3).set(st.pos);
                new Float64Array(buf, base + oPrev, vC * 3).set(st.prevPos);
                new Float64Array(buf, base + oVel, vC * 3).set(st.vel);
                new Float64Array(buf, base + oRest, vC * 3).set(st.restPos);
                new Float64Array(buf, base + oTarg, vC * 3).set(st.targetPos);
                new Float64Array(buf, base + oInvM, vC).set(st.invMass);
                if (eC) {
                    new Int32Array(buf, base + oEdges, eC * 2).set(st.edges);
                    new Float64Array(buf, base + oRestL, eC).set(st.restEdgeLen);
                    new Float64Array(buf, base + oRestH, eC * 6).set(st.restHandles);
                }
                if (bC) {
                    new Int32Array(buf, base + oBends, bC * 2).set(st.bendPairs);
                    new Float64Array(buf, base + oBendL, bC).set(st.bendRestLen);
                }
                new Uint32Array(buf, base + oAdjOff, vC + 1).set(st.adjOffsets);
                if (aC) new Uint32Array(buf, base + oAdjDat, aC).set(st.adjData);
                new Int32Array(buf, base + oStars, vC * 2).set(st.starPairsFlat);
                if (colArr.length) new Float64Array(buf, base + oCols, colArr.length).set(colArr);

                const view = new DataView(buf, base, 176);
                view.setUint32(0, vC, true); view.setUint32(4, eC, true); view.setUint32(8, bC, true);
                view.setUint32(12, aC, true); view.setUint32(16, cols.length, true);
                view.setUint32(20, base + oPos, true); view.setUint32(24, base + oPrev, true);
                view.setUint32(28, base + oVel, true); view.setUint32(32, base + oRest, true);
                view.setUint32(36, base + oTarg, true); view.setUint32(40, base + oInvM, true);
                view.setUint32(44, base + oEdges, true); view.setUint32(48, base + oRestL, true);
                view.setUint32(52, base + oRestH, true); view.setUint32(56, base + oBends, true);
                view.setUint32(60, base + oBendL, true); view.setUint32(64, base + oAdjOff, true);
                view.setUint32(68, base + oAdjDat, true); view.setUint32(72, base + oStars, true);
                view.setUint32(76, base + oCols, true); view.setUint32(80, base + oOutPos, true);
                view.setUint32(84, base + oOutH, true); view.setUint32(88, base + oStats, true);
                view.setUint32(92, params.substeps ?? 4, true);
                view.setUint32(96, params.groundY != null ? 1 : 0, true);
                view.setUint32(100, 0, true);
                view.setFloat64(104, params.dt ?? (1 / 60), true);
                const g = params.gravity || [0, -9810, 0];
                view.setFloat64(112, g[0], true); view.setFloat64(120, g[1], true); view.setFloat64(128, g[2], true);
                view.setFloat64(136, params.damping ?? 0.04, true);
                view.setFloat64(144, params.stiffness ?? 0.9, true);
                view.setFloat64(152, params.bendStiffness ?? 0.25, true);
                view.setFloat64(160, params.followStiffness ?? 0, true);
                view.setFloat64(168, params.groundY ?? 0, true);

                if (!ex.frame_wasm_spline_physics_step(base)) throw new Error(lastError());
                st.pos.set(new Float64Array(mem.buffer, base + oPos, vC * 3));
                st.prevPos.set(new Float64Array(mem.buffer, base + oPrev, vC * 3));
                st.vel.set(new Float64Array(mem.buffer, base + oVel, vC * 3));
                st.outPos.set(new Float32Array(mem.buffer, base + oOutPos, vC * 3));
                if (eC) st.outHandles.set(new Float32Array(mem.buffer, base + oOutH, eC * 6));
                const stats = new Float64Array(mem.buffer, base + oStats, 2);
                return { kineticEnergy: stats[0], maxDisplacement: stats[1] };
            } finally {
                ex.frame_wasm_free(base);
            }
        },

        softSelectionWeights(positions, indices, seeds, radius, matrix = null) {
            const p = allocBytes(positions);
            const ix = allocBytes(indices);
            const s = allocBytes(seeds instanceof Uint32Array ? seeds : Uint32Array.from(seeds));
            const m = matrix ? allocBytes(Float64Array.from(matrix)) : 0;
            try {
                const raw = takeBytesHandle(ex.frame_wasm_soft_selection_weights(p, positions.length / 3, ix, indices.length, s, seeds.length, radius, m));
                return new Float32Array(raw.buffer, raw.byteOffset, raw.byteLength / 4).slice();
            } finally {
                ex.frame_wasm_free(p); ex.frame_wasm_free(ix); ex.frame_wasm_free(s); if (m) ex.frame_wasm_free(m);
            }
        },

        meshDelete(positions, indices, uv, mode, removeIds) {
            const p = allocBytes(positions);
            const ix = allocBytes(indices);
            const u = uv ? allocBytes(uv) : 0;
            const idsArr = removeIds instanceof Uint32Array ? removeIds : Uint32Array.from(removeIds);
            const r = idsArr.length ? allocBytes(idsArr) : 0;
            const removeCount = mode === 1 ? (idsArr.length / 2) : idsArr.length;
            let h = 0;
            try {
                h = ex.frame_wasm_mesh_delete(p, positions.length / 3, ix, indices.length, u, uv ? uv.length : 0, mode, r, removeCount);
                if (!h) throw new Error(lastError());
                const hp = ex.frame_wasm_mesh_delete_header(h);
                const view = dv();
                const vertexCount = view.getUint32(hp + 0, true);
                const triCount = view.getUint32(hp + 4, true);
                const unchanged = view.getUint32(hp + 8, true) !== 0;
                const vp = view.getUint32(hp + 12, true);
                const ip = view.getUint32(hp + 16, true);
                const up = view.getUint32(hp + 20, true);
                const sp = view.getUint32(hp + 24, true);
                const sourceFaces = sp && triCount ? new Int32Array(mem.buffer, sp, triCount).slice() : new Int32Array(triCount);
                if (unchanged) {
                    return { vertices: positions, indices, uv: uv || null, sourceFaces, vertexCount, triangleCount: triCount, nativeExact: true };
                }
                return {
                    vertices: vp ? new Float32Array(mem.buffer, vp, vertexCount * 3).slice() : new Float32Array(0),
                    indices: ip ? new Uint32Array(mem.buffer, ip, triCount * 3).slice() : new Uint32Array(0),
                    uv: up ? new Float32Array(mem.buffer, up, triCount * 6).slice() : null,
                    sourceFaces,
                    vertexCount, triangleCount: triCount, nativeExact: true,
                };
            } finally {
                if (h) ex.frame_wasm_mesh_delete_free(h);
                ex.frame_wasm_free(p); ex.frame_wasm_free(ix); if (u) ex.frame_wasm_free(u); if (r) ex.frame_wasm_free(r);
            }
        },

        polygonKernel(d) {
            const parseEdgePair = (s) => {
                if (typeof s === 'string') {
                    const sep = s.indexOf(':');
                    if (sep > 0) {
                        const a = +s.slice(0, sep), b = +s.slice(sep + 1);
                        if (Number.isInteger(a) && Number.isInteger(b) && a >= 0 && b >= 0) return [a >>> 0, b >>> 0];
                    }
                } else if (typeof s === 'number' && Number.isInteger(s) && s >= 0) {
                    const lo = Math.floor(s / 67108864), hi = s - lo * 67108864;
                    return [lo >>> 0, hi >>> 0];
                }
                return [0xffffffff, 0xffffffff];
            };
            const packEdges = (list) => {
                const out = new Uint32Array(list.length * 2);
                for (let i = 0; i < list.length; ++i) {
                    const [a, b] = parseEdgePair(list[i]);
                    out[i * 2] = a; out[i * 2 + 1] = b;
                }
                return out;
            };
            const posF32 = d.vertices instanceof Float32Array ? d.vertices : Float32Array.from(d.vertices);
            const idxU32 = d.indices instanceof Uint32Array ? d.indices : Uint32Array.from(d.indices);
            const uvF32 = d.uv ? (d.uv instanceof Float32Array ? d.uv : Float32Array.from(d.uv)) : null;
            const vCount = (posF32.length / 3) >>> 0, triCount = (idxU32.length / 3) >>> 0;

            if (d.op === 'soft') {
                if (!(d.radius > 0) || !d.seeds?.length || d.seeds.some(i => !Number.isInteger(i) || i < 0 || i >= vCount)) {
                    throw new Error('Soft Selection needs a positive radius and selected vertices');
                }
                return { weights: api.softSelectionWeights(posF32, idxU32, d.seeds, d.radius, d.matrix || null) };
            }
            if (d.op === 'delete') {
                const mode = d.mode === 'polygon' ? 2 : d.mode === 'edge' ? 1 : 0;
                const rArr = mode === 1
                    ? packEdges(d.removeEdges || [])
                    : Uint32Array.from(((mode === 2 ? d.removeFaces : d.removeVertices) || []).filter(x => Number.isInteger(x) && x >= 0));
                const res = api.meshDelete(posF32, idxU32, uvF32, mode, rArr);
                if (res.vertices === posF32) res.vertices = d.vertices;
                if (res.indices === idxU32) res.indices = d.indices;
                if (uvF32 && res.uv === uvF32) res.uv = d.uv;
                return res;
            }

            const takePolyEdit = (h) => {
                if (!h) throw new Error(lastError());
                try {
                    const hp = ex.frame_wasm_poly_edit_header(h);
                    if (!hp) throw new Error('Invalid WASM polygon edit header');
                    const view = dv();
                    const vc = view.getUint32(hp + 0, true);
                    const tc = view.getUint32(hp + 4, true);
                    const fl = view.getUint32(hp + 8, true);
                    const created = view.getInt32(hp + 12, true);
                    const vp = view.getUint32(hp + 16, true);
                    const ip = view.getUint32(hp + 20, true);
                    const up = view.getUint32(hp + 24, true);
                    const sp = view.getUint32(hp + 28, true);
                    if (fl & 2) return { vertexCount: vc, triangleCount: tc };
                    const out = {
                        vertices: vp && vc ? new Float32Array(mem.buffer, vp, vc * 3).slice() : new Float32Array(0),
                        indices: ip && tc ? new Uint32Array(mem.buffer, ip, tc * 3).slice() : new Uint32Array(0),
                        uv: uvF32 ? (up && tc ? new Float32Array(mem.buffer, up, tc * 6).slice() : new Float32Array(0)) : null,
                        sourceFaces: sp && tc ? new Int32Array(mem.buffer, sp, tc).slice() : new Int32Array(tc),
                        vertexCount: vc,
                        triangleCount: tc,
                        nativeExact: true,
                        createdVertex: (fl & 4) ? created : d.createdVertex,
                    };
                    return out;
                } finally {
                    ex.frame_wasm_poly_edit_free(h);
                }
            };

            const pPos = posF32.length ? allocBytes(posF32) : ex.frame_wasm_alloc(4);
            const pIdx = idxU32.length ? allocBytes(idxU32) : ex.frame_wasm_alloc(4);
            const pUv = uvF32?.length ? allocBytes(uvF32) : 0;
            const extraAllocs = [];
            const allocTemp = (arr) => { const ptr = allocBytes(arr); extraAllocs.push(ptr); return ptr; };
            try {
                if (d.op === 'availability') {
                    const bits = ex.frame_wasm_poly_availability(pPos, vCount, pIdx, idxU32.length >>> 0);
                    if (!bits) throw new Error(lastError());
                    return { closeHole: (bits & 2) !== 0, bridge: (bits & 4) !== 0 };
                }
                if (d.op === 'boundary' || d.op === 'loop') {
                    const isLoop = d.op === 'loop' ? 1 : 0;
                    let targetKind = 0, tA = 0, tB = 0;
                    if (isLoop) {
                        [tA, tB] = parseEdgePair(d.edge);
                        targetKind = tA === 0xffffffff ? 3 : 1;
                    } else if (d.edge !== undefined) {
                        [tA, tB] = parseEdgePair(d.edge);
                        targetKind = tA === 0xffffffff ? 3 : 1;
                    } else if (d.vertex !== undefined) {
                        if (Number.isInteger(d.vertex) && d.vertex >= 0) { targetKind = 2; tA = d.vertex >>> 0; }
                        else targetKind = 3;
                    }
                    const raw = takeBytesHandle(ex.frame_wasm_poly_loop_or_boundary(
                        pPos, vCount, pIdx, idxU32.length >>> 0, isLoop, targetKind, tA, tB));
                    const words = new Uint32Array(raw.buffer, raw.byteOffset, raw.byteLength >>> 2);
                    const found = (words[0] & 1) !== 0, closed = (words[0] & 2) !== 0, cnt = words[1];
                    if (!isLoop && !found) return { vertices: [], edges: [] };
                    const ids = Array.from(words.subarray(2, 2 + cnt));
                    const fmt = (a, b) => a < b ? a + ':' + b : b + ':' + a;
                    if (!isLoop) {
                        return { vertices: ids, edges: ids.map((v, i) => fmt(v, ids[(i + 1) % ids.length])), closed: true };
                    }
                    return {
                        vertices: ids,
                        edges: ids.slice(1).map((b, i) => fmt(ids[i], b)).concat(closed ? [fmt(ids[ids.length - 1], ids[0])] : []),
                        closed,
                    };
                }
                if (d.op === 'addPoint') {
                    if (d.edge) {
                        const [tA, tB] = parseEdgePair(d.edge);
                        const t = d.t ?? 0.5;
                        return takePolyEdit(ex.frame_wasm_poly_add_point(
                            pPos, vCount, pIdx, idxU32.length >>> 0, pUv, uvF32 ? uvF32.length >>> 0 : 0,
                            1, tA, tB, +t, 0, 0));
                    }
                    if (!Number.isInteger(d.face) || d.face < 0 || d.face >= triCount) throw new Error('Choose a triangle');
                    const w = d.barycentric || [1 / 3, 1 / 3, 1 / 3];
                    if (w.length !== 3) throw new Error('Point must lie inside the triangle');
                    return takePolyEdit(ex.frame_wasm_poly_add_point(
                        pPos, vCount, pIdx, idxU32.length >>> 0, pUv, uvF32 ? uvF32.length >>> 0 : 0,
                        0, d.face >>> 0, 0, +w[0], +w[1], +w[2]));
                }
                if (d.op === 'closeHole') {
                    let flags = d.interactive ? 1 : 0, tA = 0, tB = 0;
                    if (d.edge !== undefined) {
                        [tA, tB] = parseEdgePair(d.edge);
                        flags |= (tA === 0xffffffff ? 4 : 2);
                    } else if (d.vertex !== undefined) {
                        if (Number.isInteger(d.vertex) && d.vertex >= 0) { flags |= 8; tA = d.vertex >>> 0; }
                        else flags |= 4;
                    }
                    const selE = d.selectedEdges?.length ? packEdges(d.selectedEdges) : null;
                    const selV = d.selectedVertices?.length ? Uint32Array.from(d.selectedVertices.filter(x => Number.isInteger(x) && x >= 0)) : null;
                    const selF = d.selectedFaces?.length ? Uint32Array.from(d.selectedFaces.filter(x => Number.isInteger(x) && x >= 0)) : null;
                    return takePolyEdit(ex.frame_wasm_poly_close_hole(
                        pPos, vCount, pIdx, idxU32.length >>> 0, pUv, uvF32 ? uvF32.length >>> 0 : 0,
                        flags, tA, tB,
                        selE?.length ? allocTemp(selE) : 0, selE ? (selE.length >>> 1) : 0,
                        selV?.length ? allocTemp(selV) : 0, selV ? selV.length : 0,
                        selF?.length ? allocTemp(selF) : 0, selF ? selF.length : 0));
                }
                if (d.op === 'bridge') {
                    const hasExplicit = d.edges?.length ? 1 : 0;
                    const eArr = hasExplicit ? packEdges(d.edges) : null;
                    return takePolyEdit(ex.frame_wasm_poly_bridge(
                        pPos, vCount, pIdx, idxU32.length >>> 0, pUv, uvF32 ? uvF32.length >>> 0 : 0,
                        eArr?.length ? allocTemp(eArr) : 0, eArr ? (eArr.length >>> 1) : 0, hasExplicit));
                }
                if (d.op === 'lineCut') {
                    if (!d.line || d.line.length < 2) throw new Error('Line Cut needs projected vertices and a line');
                    let flags = 0, pProjOrScreen = 0, screenLen = 0;
                    if (d.projection) {
                        flags |= 1;
                        const q = d.projection, pr = new Float64Array(22);
                        pr.set(q.matrix, 0); pr.set(q.rect, 12); pr.set(q.offset, 16);
                        pr[19] = q.orthographic ? 1 : 0; pr[20] = q.zoom; pr[21] = q.focal;
                        pProjOrScreen = allocTemp(pr);
                    } else {
                        if (!d.screen || d.screen.length !== vCount * 3) throw new Error('Line Cut needs projected vertices and a line');
                        const sc = d.screen instanceof Float64Array ? d.screen : Float64Array.from(d.screen);
                        screenLen = sc.length >>> 0;
                        pProjOrScreen = screenLen ? allocTemp(sc) : 0;
                    }
                    const ln = new Float64Array(d.line.length * 2);
                    for (let i = 0; i < d.line.length; ++i) { ln[i * 2] = d.line[i][0]; ln[i * 2 + 1] = d.line[i][1]; }
                    const pLine = allocTemp(ln);
                    let pVis = 0, visCnt = 0;
                    if (d.visibleLines != null) {
                        flags |= 2;
                        visCnt = d.visibleLines.length >>> 0;
                        if (visCnt) {
                            const vr = new Float64Array(visCnt * 9);
                            for (let i = 0; i < visCnt; ++i) {
                                const r = d.visibleLines[i], o = i * 9;
                                vr[o] = r.segment; vr[o + 1] = r.face;
                                vr[o + 2] = r.a[0]; vr[o + 3] = r.a[1]; vr[o + 4] = r.b[0]; vr[o + 5] = r.b[1];
                                vr[o + 6] = r.start; vr[o + 7] = r.end; vr[o + 8] = r.step;
                            }
                            pVis = allocTemp(vr);
                        }
                    }
                    const cf = d.cutFaces?.length ? Uint32Array.from(d.cutFaces.filter(x => Number.isInteger(x) && x >= 0)) : null;
                    const ce = d.cutEdges?.length ? packEdges(d.cutEdges) : null;
                    return takePolyEdit(ex.frame_wasm_poly_line_cut(
                        pPos, vCount, pIdx, idxU32.length >>> 0, pUv, uvF32 ? uvF32.length >>> 0 : 0,
                        flags, pProjOrScreen, screenLen, pLine, d.line.length >>> 0,
                        pVis, visCnt,
                        cf?.length ? allocTemp(cf) : 0, cf ? cf.length : 0,
                        ce?.length ? allocTemp(ce) : 0, ce ? (ce.length >>> 1) : 0));
                }
                throw new Error('Unknown polygon operation');
            } finally {
                for (const ptr of extraAllocs) ex.frame_wasm_free(ptr);
                if (pUv) ex.frame_wasm_free(pUv);
                ex.frame_wasm_free(pIdx);
                ex.frame_wasm_free(pPos);
            }
        },

        surfaceSampleAreas(positions, indices, cols9) {
            const p = allocBytes(positions), ix = allocBytes(indices), m = allocBytes(Float64Array.from(cols9));
            try {
                const raw = takeBytesHandle(ex.frame_wasm_surface_sample_areas(p, positions.length / 3, ix, indices.length, m));
                const f64 = new Float64Array(raw.buffer, raw.byteOffset, raw.byteLength / 8);
                return { total: f64[0], cumulative: f64.slice(1) };
            } finally {
                ex.frame_wasm_free(p); ex.frame_wasm_free(ix); ex.frame_wasm_free(m);
            }
        },

        surfaceSamplePoints(positions, indices, cumulative, totalArea, count, seed) {
            const p = allocBytes(positions), ix = allocBytes(indices), c = allocBytes(cumulative);
            try {
                const raw = takeBytesHandle(ex.frame_wasm_surface_sample_points(p, positions.length / 3, ix, indices.length, c, cumulative.length, totalArea, count >>> 0, seed >>> 0));
                return new Float64Array(raw.buffer, raw.byteOffset, raw.byteLength / 8).slice();
            } finally {
                ex.frame_wasm_free(p); ex.frame_wasm_free(ix); ex.frame_wasm_free(c);
            }
        },

        surfaceSamplePointsRange(positions, indices, cumulative, totalArea, first, stride, count, seed) {
            const n = count >>> 0;
            const p = allocBytes(positions), ix = allocBytes(indices), c = allocBytes(cumulative);
            const outBytes = n * 48;
            const outPtr = outBytes ? ex.frame_wasm_alloc(outBytes) : 0;
            const seedPtr = ex.frame_wasm_alloc(4);
            if ((outBytes && !outPtr) || !seedPtr) {
                if (seedPtr) ex.frame_wasm_free(seedPtr);
                if (outPtr) ex.frame_wasm_free(outPtr);
                ex.frame_wasm_free(p); ex.frame_wasm_free(ix); ex.frame_wasm_free(c);
                throw new Error('Could not allocate Cloner surface sample storage');
            }
            const fLo = first >>> 0, fHi = Math.floor(first / 4294967296) >>> 0;
            const sLo = stride >>> 0, sHi = Math.floor(stride / 4294967296) >>> 0;
            try {
                if (!ex.frame_wasm_surface_sample_points_range(p, positions.length / 3, ix, indices.length, c, cumulative.length, totalArea, fLo, fHi, sLo, sHi, n, seed >>> 0, outPtr, seedPtr)) {
                    throw new Error(lastError());
                }
                return n ? new Float64Array(mem.buffer, outPtr, n * 6).slice() : new Float64Array(0);
            } finally {
                ex.frame_wasm_free(seedPtr);
                if (outPtr) ex.frame_wasm_free(outPtr);
                ex.frame_wasm_free(p); ex.frame_wasm_free(ix); ex.frame_wasm_free(c);
            }
        },

        createClonerPath(polylines, relativeMat16, step, offset, tangent) {
            const seqs = polylines || [];
            let totalPts = 0;
            for (const seq of seqs) totalPts += seq.points.length;
            const pts = new Float64Array(totalPts * 3);
            const counts = new Uint32Array(seqs.length);
            const closed = new Uint32Array(seqs.length);
            let at = 0;
            for (let s = 0; s < seqs.length; s++) {
                const sp = seqs[s].points;
                counts[s] = sp.length;
                closed[s] = seqs[s].closed ? 1 : 0;
                for (let k = 0; k < sp.length; k++) {
                    pts[at++] = sp[k][0]; pts[at++] = sp[k][1]; pts[at++] = sp[k][2];
                }
            }
            const pPts = pts.byteLength ? allocBytes(pts) : 0;
            const pCnt = counts.byteLength ? allocBytes(counts) : 0;
            const pCls = closed.byteLength ? allocBytes(closed) : 0;
            const pRel = allocBytes(Float64Array.from(relativeMat16));
            const pOut = ex.frame_wasm_alloc(8);
            if ((pts.byteLength && !pPts) || (counts.byteLength && !pCnt) || (closed.byteLength && !pCls) || !pRel || !pOut) {
                if (pOut) ex.frame_wasm_free(pOut);
                if (pRel) ex.frame_wasm_free(pRel);
                if (pCls) ex.frame_wasm_free(pCls);
                if (pCnt) ex.frame_wasm_free(pCnt);
                if (pPts) ex.frame_wasm_free(pPts);
                throw new Error('Could not allocate Cloner spline path storage');
            }
            try {
                const handle = ex.frame_wasm_cloner_path_create(pPts, pts.length, pCnt, pCls, seqs.length, pRel, step, offset, tangent ? 1 : 0, pOut);
                if (!handle) throw new Error(lastError());
                const length = new Float64Array(mem.buffer, pOut, 1)[0];
                let disposed = false;
                return {
                    handle,
                    length,
                    dispose() {
                        if (!disposed) {
                            disposed = true;
                            ex.frame_wasm_cloner_path_destroy(handle);
                        }
                    }
                };
            } finally {
                ex.frame_wasm_free(pOut);
                ex.frame_wasm_free(pRel);
                if (pCls) ex.frame_wasm_free(pCls);
                if (pCnt) ex.frame_wasm_free(pCnt);
                if (pPts) ex.frame_wasm_free(pPts);
            }
        },

        clonerPlacements(p, distribution, first, stride) {
            const axes = ['x', 'y', 'z'], vector = key => axes.map(a => p[key + ' ' + a] ?? 0);
            const { length, at, writePath, surface, pathHandle } = distribution;
            const baseSettings = [
                p.type === 'matrix' ? 0 : p.type === 'radial' ? 2 : pathHandle ? 6 : surface ? 5 : writePath ? 4 : 3,
                ...(pathHandle ? [pathHandle, 0, 0] : writePath ? [+(p.align === 'tangent'), 0, 0] : distribution.grid || [1, 1, 1]),
                ...vector('spacing'), p.radius ?? 0, p.angle ?? 0, ...vector('random position'),
                ...vector('random angle'), ...vector('random scale'), +!!p['uniform scale'], (p.seed ?? 1) >>> 0
            ];
            const settings = surface ? new Float64Array(52) : Float64Array.from(baseSettings);
            if (surface) { settings.set(baseSettings, 0); settings.set(surface.world, 20); settings.set(surface.distributor, 36); }
            let i = first, rows, cursor = 0;
            return () => {
                if (!rows || cursor === rows.length) {
                    const count = Math.min(256, Math.ceil((length - i) / stride));
                    const ptr = ex.frame_wasm_alloc(settings.byteLength + count * 128);
                    if (!ptr) throw new Error('Could not allocate Cloner placement batch');
                    try {
                        new Float64Array(mem.buffer, ptr, settings.length).set(settings);
                        const base = ptr + settings.byteLength;
                        if (!pathHandle && (at || writePath || surface)) {
                            const samples = new Float64Array(mem.buffer, base, count * 16);
                            for (let j = 0; j < count; j++) {
                                if (surface) surface.writeSample(i + j * stride, samples, j * 16);
                                else if (writePath) writePath(i + j * stride, samples, j * 16);
                                else samples.set(at(i + j * stride), j * 16);
                            }
                        }
                        if (!ex.frame_wasm_cloner_placements(ptr, length, i, stride, count, base)) throw new Error(lastError());
                        rows = new Float64Array(mem.buffer, base, count * 16).slice();
                        cursor = 0; i += count * stride;
                    } finally {
                        ex.frame_wasm_free(ptr);
                    }
                }
                const offset = cursor; cursor += 16;
                return rows.subarray(offset, cursor);
            };
        },

        fastPatchWirePack(indices, cageEdgePairs, cageEdgeRefs) {
            const ix = indices.length ? allocBytes(indices) : 0;
            const cp = cageEdgePairs.length ? allocBytes(cageEdgePairs) : 0;
            const cr = cageEdgeRefs.length ? allocBytes(cageEdgeRefs) : 0;
            let h = 0;
            try {
                h = ex.frame_wasm_fast_patch_wire_pack(ix, indices.length / 3, cp, cr, cageEdgePairs.length / 2);
                if (!h) throw new Error(lastError());
                const hp = ex.frame_wasm_fast_patch_wire_header(h);
                const view = dv();
                const uniqueEdges = view.getUint32(hp + 0, true);
                const triCount = view.getUint32(hp + 4, true);
                const wireMasksLen = view.getUint32(hp + 8, true);
                const lineStreamLen = view.getUint32(hp + 12, true);
                const cageSubEdgeCount = view.getUint32(hp + 16, true);
                const lp = view.getUint32(hp + 20, true);
                const tfp = view.getUint32(hp + 24, true);
                const wmp = view.getUint32(hp + 28, true);
                const lsp = view.getUint32(hp + 32, true);
                const cep = view.getUint32(hp + 36, true);
                return {
                    uniqueEdges,
                    lines: lp ? new Uint32Array(mem.buffer, lp, uniqueEdges * 2).slice() : new Uint32Array(0),
                    triWireFlags: tfp ? new Uint32Array(mem.buffer, tfp, triCount).slice() : new Uint32Array(0),
                    wireMasks: wmp ? new Uint32Array(mem.buffer, wmp, wireMasksLen).slice() : new Uint32Array(0),
                    lineStream: lsp ? new Uint32Array(mem.buffer, lsp, lineStreamLen).slice() : new Uint32Array(0),
                    cageSubEdges: cep ? new Uint32Array(mem.buffer, cep, cageSubEdgeCount * 3).slice() : new Uint32Array(0),
                };
            } finally {
                if (h) ex.frame_wasm_fast_patch_wire_free(h);
                if (ix) ex.frame_wasm_free(ix); if (cp) ex.frame_wasm_free(cp); if (cr) ex.frame_wasm_free(cr);
            }
        },

        packFastPatchInput(data, fills, opts = {}) {
            const cageVertIds = opts.cageVertIds || Object.keys(data.vertices);
            const cageEdgeIds = opts.cageEdgeIds || Object.keys(data.segments);
            const vertMap = opts.vertMap || new Map(cageVertIds.map((id, i) => [id, i]));
            const edgeMap = opts.edgeMap || new Map(cageEdgeIds.map((id, i) => [id, i]));
            const seqs = Array.isArray(data.sequences) ? data.sequences : [];
            const seqMap = new Map(seqs.map((q, i) => [q.id, i]));
            const Vcage = cageVertIds.length;
            const Ecage = cageEdgeIds.length;
            const fillList = fills || [];
            const Fcage = fillList.length;

            const mode = opts.mode === 'organic' ? 'organic' : (opts.mode === 'cad' ? 'cad' : ((opts.subdiv ?? 0) > 0 ? 'organic' : 'cad'));
            const subdiv = Math.max(0, Math.min(256, Math.round(opts.subdiv ?? (mode === 'organic' ? 6 : 0))));
            const lodScale = opts.lodScale > 0 ? opts.lodScale : 1;
            const patchUV = opts.patchUV || null;
            const hasPatchUv = !!patchUV;
            const hasRingEdges = opts.ringEdges != null;
            const ringEdges = hasRingEdges ? opts.ringEdges : null;
            const cacheParameters = !!opts.cacheParameters;
            const reuse = opts.reuse || null;

            const flags = (mode === 'organic' ? 1 : 0) |
                (hasPatchUv ? 2 : 0) |
                (hasRingEdges ? 4 : 0) |
                (cacheParameters ? 8 : 0) |
                (reuse ? 16 : 0);

            let totalBytes = 48 + Vcage * 24 + Ecage * 72;
            const seqSegs = new Array(seqs.length);
            for (let i = 0; i < seqs.length; i++) {
                const segIds = seqs[i].segments || [];
                const mapped = [];
                for (let j = 0; j < segIds.length; j++) {
                    const idx = edgeMap.get(segIds[j]);
                    if (idx !== undefined) mapped.push(idx);
                }
                seqSegs[i] = mapped;
                totalBytes += 8 + mapped.length * 4;
            }
            for (let fi = 0; fi < Fcage; fi++) {
                const loops = fillList[fi].loops || [];
                totalBytes += 12;
                for (let li = 0; li < loops.length; li++) {
                    totalBytes += 4 + loops[li].length * 8;
                }
            }
            let uvEntries = null;
            if (hasPatchUv) {
                uvEntries = new Array(Fcage);
                for (let fi = 0; fi < Fcage; fi++) {
                    const fill = fillList[fi];
                    if (fill.edgeKey === undefined) {
                        fill.edgeKey = [...new Set(fill.loops.flatMap(l => l.map(r => r.edge)))].sort().join('|');
                    }
                    const entry = patchUV.byIndex?.[fi] ?? patchUV.byKey?.get(fill.edgeKey) ?? null;
                    uvEntries[fi] = entry && entry.length ? entry : null;
                    totalBytes += 4 + (uvEntries[fi] ? uvEntries[fi].length * 16 : 0);
                }
            }
            const ringIndices = [];
            if (hasRingEdges) {
                for (const id of ringEdges) {
                    const idx = edgeMap.get(id);
                    if (idx !== undefined) ringIndices.push(idx);
                }
                totalBytes += ringIndices.length * 4;
            }
            let rDirtyE = null, rDirtyC = null, rOldSub = null, rOldOff = null, rOldParams = null, rOldHard = null, rIncS = null, rIncC = null, rOldKnot = 0;
            if (reuse) {
                rDirtyE = reuse.jobs?.edges || [];
                rDirtyC = reuse.jobs?.cells || [];
                const lod = reuse.lod;
                rOldSub = lod?.edgeSubdivs || [];
                rOldOff = lod?.edgeVertOffset || [];
                rOldKnot = lod?.knotCount || 0;
                rOldParams = lod?.parameters || [];
                rOldHard = lod?.patchHardEdges || [];
                rIncS = lod?.incidence?.starts || [];
                rIncC = lod?.incidence?.cells || [];
                totalBytes += 32 + (rDirtyE.length + rDirtyC.length + rOldSub.length + rOldOff.length + rOldHard.length + rIncS.length + rIncC.length) * 4 + rOldParams.length * 8;
            }

            const buf = new ArrayBuffer(totalBytes);
            const v = new DataView(buf);
            let o = 0;
            v.setUint32(o, 0x31505046, true); o += 4;
            v.setUint32(o, flags, true); o += 4;
            v.setUint32(o, subdiv, true); o += 4;
            v.setUint32(o, Vcage, true); o += 4;
            v.setUint32(o, Ecage, true); o += 4;
            v.setUint32(o, seqs.length, true); o += 4;
            v.setUint32(o, Fcage, true); o += 4;
            v.setUint32(o, ringIndices.length, true); o += 4;
            v.setFloat64(o, +(data.approximation?.angle ?? 10) || 10, true); o += 8;
            v.setFloat64(o, lodScale, true); o += 8;

            for (let i = 0; i < Vcage; i++) {
                const p = data.vertices[cageVertIds[i]];
                v.setFloat64(o, p[0], true); v.setFloat64(o + 8, p[1], true); v.setFloat64(o + 16, p[2], true); o += 24;
            }
            for (let i = 0; i < Ecage; i++) {
                const e = data.segments[cageEdgeIds[i]];
                const ha = e.ha || [0, 0, 0], hb = e.hb || [0, 0, 0];
                const sq = e.sequence !== undefined ? seqMap.get(e.sequence) : undefined;
                const hasAng = e.approximation?.angle !== undefined && e.approximation?.angle !== null;
                v.setUint32(o, vertMap.get(e.a), true); o += 4;
                v.setUint32(o, vertMap.get(e.b), true); o += 4;
                v.setUint32(o, sq !== undefined ? sq : 0xffffffff, true); o += 4;
                v.setUint32(o, hasAng ? 1 : 0, true); o += 4;
                v.setFloat64(o, hasAng ? +e.approximation.angle || 0 : 0, true); o += 8;
                v.setFloat64(o, ha[0], true); v.setFloat64(o + 8, ha[1], true); v.setFloat64(o + 16, ha[2], true); o += 24;
                v.setFloat64(o, hb[0], true); v.setFloat64(o + 8, hb[1], true); v.setFloat64(o + 16, hb[2], true); o += 24;
            }
            for (let i = 0; i < seqs.length; i++) {
                const mapped = seqSegs[i];
                v.setUint32(o, seqs[i].closed ? 1 : 0, true); o += 4;
                v.setUint32(o, mapped.length, true); o += 4;
                for (let j = 0; j < mapped.length; j++) { v.setUint32(o, mapped[j], true); o += 4; }
            }
            for (let fi = 0; fi < Fcage; fi++) {
                const fill = fillList[fi];
                const gridKind = fill.grid === 'lathe' ? 2 : fill.grid ? 1 : 0;
                const loops = fill.loops || [];
                v.setUint32(o, gridKind, true); o += 4;
                v.setUint32(o, fill.planar ? 1 : 0, true); o += 4;
                v.setUint32(o, loops.length, true); o += 4;
                for (let li = 0; li < loops.length; li++) {
                    const loop = loops[li];
                    v.setUint32(o, loop.length, true); o += 4;
                    for (let ri = 0; ri < loop.length; ri++) {
                        const r = loop[ri];
                        v.setUint32(o, edgeMap.get(r.edge), true); o += 4;
                        v.setUint32(o, r.reversed ? 1 : 0, true); o += 4;
                    }
                }
            }
            if (hasPatchUv) {
                for (let fi = 0; fi < Fcage; fi++) {
                    const entry = uvEntries[fi];
                    const n = entry ? entry.length : 0;
                    v.setUint32(o, n, true); o += 4;
                    for (let k = 0; k < n; k++) {
                        v.setFloat64(o, entry[k][0], true); v.setFloat64(o + 8, entry[k][1], true); o += 16;
                    }
                }
            }
            if (hasRingEdges) {
                for (let i = 0; i < ringIndices.length; i++) { v.setUint32(o, ringIndices[i], true); o += 4; }
            }
            if (reuse) {
                v.setUint32(o, rDirtyE.length, true); o += 4;
                v.setUint32(o, rDirtyC.length, true); o += 4;
                v.setUint32(o, rOldSub.length, true); o += 4;
                v.setUint32(o, rOldKnot >>> 0, true); o += 4;
                v.setUint32(o, rOldParams.length, true); o += 4;
                v.setUint32(o, rOldHard.length, true); o += 4;
                v.setUint32(o, rIncS.length, true); o += 4;
                v.setUint32(o, rIncC.length, true); o += 4;
                for (let i = 0; i < rDirtyE.length; i++) { v.setUint32(o, rDirtyE[i], true); o += 4; }
                for (let i = 0; i < rDirtyC.length; i++) { v.setUint32(o, rDirtyC[i], true); o += 4; }
                for (let i = 0; i < rOldSub.length; i++) { v.setUint32(o, rOldSub[i], true); o += 4; }
                for (let i = 0; i < rOldOff.length; i++) { v.setUint32(o, rOldOff[i], true); o += 4; }
                for (let i = 0; i < rOldParams.length; i++) { v.setFloat64(o, rOldParams[i], true); o += 8; }
                for (let i = 0; i < rOldHard.length; i++) { v.setUint32(o, rOldHard[i], true); o += 4; }
                for (let i = 0; i < rIncS.length; i++) { v.setUint32(o, rIncS[i], true); o += 4; }
                for (let i = 0; i < rIncC.length; i++) { v.setUint32(o, rIncC[i], true); o += 4; }
            }
            return { bytes: new Uint8Array(buf), cageVertIds, cageEdgeIds, edgeMap, vertMap };
        },

        compileFastPatchTopology(data, resolvedCells, optsOrN = 0, patchUVArg = null) {
            const opts = typeof optsOrN === 'object' && optsOrN !== null ? optsOrN : { subdiv: optsOrN, lodScale: 1, patchUV: patchUVArg };
            const mode = opts.mode === 'organic' ? 'organic' : (opts.mode === 'cad' ? 'cad' : ((opts.subdiv ?? opts.fsubdiv ?? 0) > 0 ? 'organic' : 'cad'));
            const subdiv = Math.max(0, Math.min(256, Math.round(opts.subdiv ?? opts.fsubdiv ?? (mode === 'organic' ? 6 : 0))));
            const lodScale = opts.lodScale > 0 ? opts.lodScale : 1;
            const patchUV = opts.patchUV ?? patchUVArg ?? null;
            const fills = resolvedCells.fills;
            const packed = api.packFastPatchInput(data, fills, {
                mode, subdiv, lodScale, patchUV,
                ringEdges: opts.ringEdges ?? null,
                cacheParameters: !!opts.cacheParameters,
                reuse: opts.reuse || null,
            });
            const pIn = allocBytes(packed.bytes);
            let h = 0;
            try {
                h = ex.frame_wasm_fast_patch_compile(pIn, packed.bytes.byteLength);
                if (!h) throw new Error(lastError());
                const hp = ex.frame_wasm_fast_patch_plan_header(h);
                if (!hp) throw new Error('Invalid WASM FastPatch plan header');
                const view = dv();
                let o = hp;
                const u32 = () => { const x = view.getUint32(o, true); o += 4; return x; };
                const resMode = u32() === 1 ? 'organic' : 'cad';
                const resSubdiv = u32();
                const resRawSubdiv = u32();
                const maxEdgeSubdiv = u32();
                const resFlags = u32();
                const vertexCount = u32();
                const boundaryVertCount = u32();
                const triangleCount = u32();
                const aliasCount = u32();
                const gpuCellCount = u32();
                const uniqueEdges = u32();
                const knotCount = u32();
                const baseEdgeCount = u32();
                const virtualEdgeCount = u32();
                const fillCount = u32();
                const patchHardEdgesLen = u32();
                const cellDefsLen = u32();
                const aliasTasksLen = u32();
                const wireMasksLen = u32();
                const lineStreamLen = u32();
                const cageSubEdgeCount = u32();
                const incStartsLen = u32();
                const incCellsLen = u32();
                const jobOffsetsLen = u32();
                const uvLen = u32();
                const paramsLen = u32();
                const virtualEdgeEndpointsPtr = u32();
                const edgeEndpointsPtr = u32();
                const edgeSubdivsPtr = u32();
                const edgeVertOffsetPtr = u32();
                const patchHardEdgesPtr = u32();
                const cellDefsPtr = u32();
                const aliasTasksPtr = u32();
                const indicesPtr = u32();
                const renderIndicesPtr = u32();
                const linesPtr = u32();
                const wireMasksPtr = u32();
                const triWireFlagsPtr = u32();
                const lineStreamPtr = u32();
                const cageSubEdgesPtr = u32();
                const faceRangesPtr = u32();
                const cellRangesPtr = u32();
                const incStartsPtr = u32();
                const incCellsPtr = u32();
                const jobOffsetsPtr = u32();
                const uvPtr = u32();
                const paramsPtr = u32();
                o += 4; // pad
                const resLodScale = view.getFloat64(o, true); o += 8;
                const avgPatchSize = view.getFloat64(o, true);

                const sliceU32 = (ptr, len) => (ptr && len) ? new Uint32Array(mem.buffer, ptr, len).slice() : new Uint32Array(0);
                const sliceF32 = (ptr, len) => (ptr && len) ? new Float32Array(mem.buffer, ptr, len).slice() : new Float32Array(0);
                const sliceF64 = (ptr, len) => (ptr && len) ? new Float64Array(mem.buffer, ptr, len).slice() : new Float64Array(0);

                const virtRaw = sliceU32(virtualEdgeEndpointsPtr, virtualEdgeCount * 2);
                const allEdgeIds = virtualEdgeCount ? packed.cageEdgeIds.slice() : packed.cageEdgeIds;
                if (virtualEdgeCount) {
                    for (let i = 0; i < virtualEdgeCount; i++) {
                        allEdgeIds.push([packed.cageVertIds[virtRaw[i * 2]], packed.cageVertIds[virtRaw[i * 2 + 1]]]);
                    }
                }
                const cseRaw = sliceU32(cageSubEdgesPtr, cageSubEdgeCount * 3);
                const cageSubEdgeRefs = [];
                for (let i = 0; i < cseRaw.length; i += 3) {
                    cageSubEdgeRefs.push(cseRaw[i], [packed.cageEdgeIds[cseRaw[i + 1]], cseRaw[i + 2]]);
                }
                const frRaw = sliceU32(faceRangesPtr, fillCount * 2);
                const crRaw = sliceU32(cellRangesPtr, fillCount * 2);
                const faceRanges = new Array(fillCount);
                const cellRanges = new Array(fillCount);
                for (let i = 0; i < fillCount; i++) {
                    faceRanges[i] = [frRaw[i * 2], frRaw[i * 2 + 1]];
                    cellRanges[i] = [crRaw[i * 2], crRaw[i * 2 + 1]];
                }
                const incidence = (resFlags & 2) ? {
                    starts: sliceU32(incStartsPtr, incStartsLen),
                    cells: sliceU32(incCellsPtr, incCellsLen),
                    offsets: sliceU32(jobOffsetsPtr, jobOffsetsLen),
                } : null;

                return {
                    mode: resMode, subdiv: resSubdiv, rawSubdiv: resRawSubdiv, lodScale: resLodScale, maxEdgeSubdiv,
                    closed: (resFlags & 1) !== 0, vertexCount, boundaryVertCount, triangleCount, aliasCount, gpuCellCount,
                    uniqueEdges, avgPatchSize,
                    cageVertIds: packed.cageVertIds, cageEdgeIds: allEdgeIds, edgeMap: packed.edgeMap,
                    edgeEndpoints: sliceU32(edgeEndpointsPtr, (baseEdgeCount + virtualEdgeCount) * 2),
                    edgeSubdivs: sliceU32(edgeSubdivsPtr, baseEdgeCount),
                    edgeVertOffset: sliceU32(edgeVertOffsetPtr, baseEdgeCount),
                    patchHardEdges: sliceU32(patchHardEdgesPtr, patchHardEdgesLen),
                    cellDefs: sliceU32(cellDefsPtr, cellDefsLen),
                    aliasTasks: sliceU32(aliasTasksPtr, aliasTasksLen),
                    knotCount, incidence,
                    parameters: (resFlags & 8) ? sliceF64(paramsPtr, paramsLen) : null,
                    indices: sliceU32(indicesPtr, triangleCount * 3),
                    renderIndices: sliceU32(renderIndicesPtr, triangleCount * 3),
                    lines: sliceU32(linesPtr, uniqueEdges * 2),
                    wireMasks: sliceU32(wireMasksPtr, wireMasksLen),
                    triWireFlags: sliceU32(triWireFlagsPtr, triangleCount),
                    cageSubEdgeRefs,
                    lineStream: sliceU32(lineStreamPtr, lineStreamLen),
                    faceRanges, cellRanges,
                    uv: (resFlags & 4) ? sliceF32(uvPtr, uvLen) : null,
                };
            } finally {
                if (h) ex.frame_wasm_fast_patch_plan_free(h);
                if (pIn) ex.frame_wasm_free(pIn);
            }
        },

        fastPatchHardEdges(data, fills, edgeMap, edgeSubdivs, edgeVertOffset, edgeEndpoints, partial = null) {
            const baseEdgeCount = edgeSubdivs.length;
            const cageEdgeIds = new Array(baseEdgeCount);
            for (const [id, idx] of edgeMap) if (idx < baseEdgeCount) cageEdgeIds[idx] = id;
            const packed = api.packFastPatchInput(data, fills, {
                mode: 'cad', cageEdgeIds, edgeMap,
                reuse: partial || null,
            });
            const subArr = edgeSubdivs instanceof Uint32Array ? edgeSubdivs : Uint32Array.from(edgeSubdivs);
            const offArr = edgeVertOffset instanceof Uint32Array ? edgeVertOffset : Uint32Array.from(edgeVertOffset);
            const epArr = edgeEndpoints instanceof Uint32Array ? edgeEndpoints : Uint32Array.from(edgeEndpoints);
            const epBase = epArr.length > baseEdgeCount * 2 ? epArr.subarray(0, baseEdgeCount * 2) : epArr;
            const pIn = allocBytes(packed.bytes);
            const pSub = baseEdgeCount ? allocBytes(subArr) : 0;
            const pOff = baseEdgeCount ? allocBytes(offArr) : 0;
            const pEp = baseEdgeCount ? allocBytes(epBase) : 0;
            try {
                const raw = takeBytesHandle(ex.frame_wasm_fast_patch_hard_edges(pIn, packed.bytes.byteLength, pSub, baseEdgeCount, pEp, pOff));
                return raw.byteLength ? new Uint32Array(raw.buffer, raw.byteOffset, raw.byteLength >>> 2).slice() : new Uint32Array(0);
            } finally {
                if (pEp) ex.frame_wasm_free(pEp);
                if (pOff) ex.frame_wasm_free(pOff);
                if (pSub) ex.frame_wasm_free(pSub);
                if (pIn) ex.frame_wasm_free(pIn);
            }
        },

        fastPatchSubdivKey(data, fills, hasPatchUv = false) {
            const packed = api.packFastPatchInput(data, fills || [], {
                mode: 'cad',
                patchUV: hasPatchUv ? { byIndex: [], byKey: new Map() } : null,
            });
            const pIn = allocBytes(packed.bytes);
            try {
                const raw = takeBytesHandle(ex.frame_wasm_fast_patch_subdiv_key(pIn, packed.bytes.byteLength));
                const edgeCount = packed.cageEdgeIds.length;
                const fillCount = fills ? fills.length : 0;
                const edgeSubdivs = edgeCount ? new Uint32Array(raw.buffer, raw.byteOffset, edgeCount).slice() : new Uint32Array(0);
                const cellCodes = fillCount ? new Uint8Array(raw.buffer, raw.byteOffset + edgeCount * 4, fillCount).slice() : new Uint8Array(0);
                return { edgeSubdivs, cellCodes };
            } finally {
                if (pIn) ex.frame_wasm_free(pIn);
            }
        },

        uvUnwrapMesh(positions, indices, method, axis = 1, padding = 0.01, scale = 1, subsetFaces = null) {
            const p = allocBytes(positions), ix = allocBytes(indices);
            const sf = subsetFaces ? allocBytes(subsetFaces instanceof Uint32Array ? subsetFaces : Uint32Array.from(subsetFaces)) : 0;
            try {
                const raw = takeBytesHandle(ex.frame_wasm_uv_unwrap_mesh(p, positions.length / 3, ix, indices.length / 3, sf, subsetFaces ? subsetFaces.length : 0, method, axis, padding, scale));
                return new Float32Array(raw.buffer, raw.byteOffset, raw.byteLength / 4).slice();
            } finally {
                ex.frame_wasm_free(p); ex.frame_wasm_free(ix); if (sf) ex.frame_wasm_free(sf);
            }
        },

        uvStats(uvF32, triCount) {
            const u = triCount ? allocBytes(uvF32) : 0;
            try {
                const raw = takeBytesHandle(ex.frame_wasm_uv_stats(u, triCount >>> 0));
                const d = new Float64Array(raw.buffer, raw.byteOffset, 9);
                return {
                    bounds: d[0] ? { min: [d[1], d[2]], max: [d[3], d[4]] } : { min: [0, 0], max: [1, 1] },
                    uvArea: d[5], flippedCount: d[6], outOfUnitRangeCount: d[7], islandCount: d[8],
                };
            } finally {
                if (u) ex.frame_wasm_free(u);
            }
        },

        parseMeshFormat(kind, bytes) {
            const u8Bytes = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
            const p = u8Bytes.byteLength ? allocBytes(u8Bytes) : ex.frame_wasm_alloc(1);
            let h = 0;
            try {
                if (kind === 'ply') h = ex.frame_wasm_parse_ply(p, u8Bytes.byteLength);
                else if (kind === 'vtk') h = ex.frame_wasm_parse_vtk(p, u8Bytes.byteLength);
                else if (kind === 'obj') h = ex.frame_wasm_parse_obj(p, u8Bytes.byteLength);
                else if (kind === 'stl') h = ex.frame_wasm_parse_stl(p, u8Bytes.byteLength);
                else throw new Error('Unsupported mesh parser kind: ' + kind);
                if (!h) throw new Error(lastError());
                const hp = ex.frame_wasm_parsed_mesh_header(h);
                const view = dv();
                const vertexCount = view.getUint32(hp + 0, true);
                const triCount = view.getUint32(hp + 4, true);
                const vp = view.getUint32(hp + 8, true);
                const ip = view.getUint32(hp + 12, true);
                const up = view.getUint32(hp + 16, true);
                const mp = view.getUint32(hp + 20, true);
                const ml = view.getUint32(hp + 24, true);
                const out = {
                    vertices: vp ? new Float32Array(mem.buffer, vp, vertexCount * 3).slice() : new Float32Array(0),
                    indices: ip ? new Uint32Array(mem.buffer, ip, triCount * 3).slice() : new Uint32Array(0),
                    vertexCount, triangleCount: triCount, nativeExact: true,
                };
                if (kind === 'stl') {
                    out.backend = mp && ml ? textDecoder.decode(new Uint8Array(mem.buffer, mp, ml)) : 'wasm-core';
                } else if (kind === 'obj') {
                    out.uv = up ? new Float32Array(mem.buffer, up, triCount * 6).slice() : null;
                    const meta = mp && ml ? JSON.parse(textDecoder.decode(new Uint8Array(mem.buffer, mp, ml))) : { mtllibs: [], ranges: [] };
                    out.mtllibs = meta.mtllibs;
                    out.ranges = meta.ranges;
                }
                return out;
            } finally {
                if (h) ex.frame_wasm_parsed_mesh_free(h);
                ex.frame_wasm_free(p);
            }
        },

        splineIsStraight(cp) {
            ensureSplineScratch(512);
            const wf = f64();
            for (let i = 0; i < 4; i++) {
                const p = cp[i];
                wf[(splineCpPtr >>> 3) + i * 3] = p[0];
                wf[(splineCpPtr >>> 3) + i * 3 + 1] = p[1];
                wf[(splineCpPtr >>> 3) + i * 3 + 2] = p[2];
            }
            return ex.frame_wasm_spline_is_straight(splineCpPtr) !== 0;
        },

        splineStationaryParams(cp) {
            ensureSplineScratch(512);
            const writeCp = () => {
                const wf = f64();
                const base = splineCpPtr >>> 3;
                for (let i = 0; i < 4; i++) {
                    const p = cp[i];
                    wf[base + i * 3] = p[0];
                    wf[base + i * 3 + 1] = p[1];
                    wf[base + i * 3 + 2] = p[2];
                }
            };
            writeCp();
            let count = ex.frame_wasm_spline_stationary_params(splineCpPtr, splineTPtr, splineCap) >>> 0;
            if (count > splineCap) {
                ensureSplineScratch(count);
                writeCp();
                count = ex.frame_wasm_spline_stationary_params(splineCpPtr, splineTPtr, splineCap) >>> 0;
            }
            if (!count) return [];
            const wf = f64();
            const tb = splineTPtr >>> 3;
            return Array.from(wf.subarray(tb, tb + count));
        },

        splineTurnIntegral(cp, lo = 0, hi = 1, tol = 1e-5) {
            ensureSplineScratch(512);
            const wf = f64();
            const base = splineCpPtr >>> 3;
            for (let i = 0; i < 4; i++) {
                const p = cp[i];
                wf[base + i * 3] = p[0];
                wf[base + i * 3 + 1] = p[1];
                wf[base + i * 3 + 2] = p[2];
            }
            return ex.frame_wasm_spline_turn_integral(splineCpPtr, lo, hi, tol);
        },

        splineAdaptiveBreaks(cp, angleDeg) {
            ensureSplineScratch(512);
            const writeCp = () => {
                const wf = f64();
                const base = splineCpPtr >>> 3;
                for (let i = 0; i < 4; i++) {
                    const p = cp[i];
                    wf[base + i * 3] = p[0];
                    wf[base + i * 3 + 1] = p[1];
                    wf[base + i * 3 + 2] = p[2];
                }
            };
            writeCp();
            let count = ex.frame_wasm_spline_adaptive_breaks(splineCpPtr, angleDeg, splineTPtr, splineFlagsPtr, splineCap) >>> 0;
            if (!count) throw new Error(lastError() || 'Invalid cubic control points');
            if (count > splineCap) {
                ensureSplineScratch(count);
                writeCp();
                count = ex.frame_wasm_spline_adaptive_breaks(splineCpPtr, angleDeg, splineTPtr, splineFlagsPtr, splineCap) >>> 0;
                if (!count) throw new Error(lastError() || 'Invalid cubic control points');
            }
            const wf = f64();
            const wu = u8();
            const tb = splineTPtr >>> 3;
            const out = new Array(count);
            for (let i = 0; i < count; i++) {
                const fl = wu[splineFlagsPtr + i];
                out[i] = { t: wf[tb + i], stationary: (fl & 1) !== 0, precisionLimited: (fl & 2) ? (fl & 4) !== 0 : undefined };
            }
            return out;
        },

        organicEdgeDensityOne(dx, dy, dz, ax, ay, az, bx, by, bz, out, offset = 0) {
            ensureSplineScratch(512);
            if (!ex.frame_wasm_organic_edge_density_one(dx, dy, dz, ax, ay, az, bx, by, bz, splineDensPtr)) {
                throw new Error(lastError());
            }
            const wf = f64();
            const db = splineDensPtr >>> 3;
            for (let i = 0; i < 16; i++) out[offset + i] = wf[db + i];
        },

        packOrganicDensity(verts, edges, count, start = 0, end = count) {
            if (start >= end || count <= 0) return;
            if (end - start === 1) {
                const ids = new Uint32Array(edges.buffer, edges.byteOffset, edges.length);
                const k = 8 * start, a = 4 * ids[k + 3], b = 4 * ids[k + 7], offset = 8 * count + start * 16;
                const dx = verts[b] - verts[a], dy = verts[b + 1] - verts[a + 1], dz = verts[b + 2] - verts[a + 2];
                const ax = edges[k], ay = edges[k + 1], az = edges[k + 2];
                const bx = edges[k + 4], by = edges[k + 5], bz = edges[k + 6];
                if (Math.max(ax * ax + ay * ay + az * az, bx * bx + by * by + bz * bz) <= 1e-12 * (dx * dx + dy * dy + dz * dz)) {
                    edges[offset] = 0;
                    return;
                }
                ensureSplineScratch(512);
                if (!ex.frame_wasm_organic_edge_density_one(dx, dy, dz, ax, ay, az, bx, by, bz, splineDensPtr)) {
                    throw new Error(lastError());
                }
                const wf = f64();
                const db = splineDensPtr >>> 3;
                for (let j = 0; j < 16; j++) edges[offset + j] = wf[db + j];
                return;
            }
            const vertCount = (verts.length / 4) >>> 0;
            const pVerts = allocBytes(verts);
            const pEdges = allocBytes(edges);
            try {
                if (!ex.frame_wasm_organic_edge_density_pack(pVerts, vertCount, pEdges, count >>> 0, start >>> 0, end >>> 0)) {
                    throw new Error(lastError());
                }
                const tailStart = 8 * count + start * 16;
                const tailEnd = 8 * count + end * 16;
                const eb = pEdges >>> 2;
                edges.set(f32().subarray(eb + tailStart, eb + tailEnd), tailStart);
            } finally {
                ex.frame_wasm_free(pEdges);
                ex.frame_wasm_free(pVerts);
            }
        },

        splinePrimitive(type, params = {}, applyOffset = false) {
            const kindMap = { square: 1, circle: 2, polyhedron: 3, helix: 4, gear: 5, pulley: 6 };
            const kind = kindMap[type] || 0;
            if (!kind) throw new Error('Unsupported spline primitive type: ' + type);
            const p = params || {};
            const n = (k1, k2) => {
                const v = k2 !== undefined && p[k1] === undefined ? p[k2] : p[k1];
                const num = Number(v);
                return Number.isFinite(num) ? num : 0;
            };
            const rawApprox = Number.isFinite(+p.approximation) ? +p.approximation
                : Number.isFinite(+p['angle approximation']) ? +p['angle approximation']
                : Number.isFinite(+p.subdivs) ? 360 / Math.max(3, +p.subdivs)
                : 10;
            const approx = Math.max(1, Math.min(180, Math.round(rawApprox)));
            const arr = new Float64Array(11);
            arr[0] = n('w', 'side 1');
            arr[1] = n('h', 'side 2');
            arr[2] = n('diameter');
            arr[3] = n('faces');
            arr[4] = n('startDiameter', 'start diameter');
            arr[5] = n('endDiameter', 'end diameter');
            arr[6] = n('turns');
            arr[7] = n('pitch');
            arr[8] = n('teeth');
            arr[9] = n('module');
            arr[10] = n('boreDiameter', 'bore diameter');
            const profStr = String(p.profile || 'GT2');
            const profBytes = textEncoder.encode(profStr);
            const pArr = allocBytes(arr);
            const pProf = profBytes.length ? allocBytes(profBytes) : 0;
            let bytes;
            try {
                const h = ex.frame_wasm_spline_primitive(kind, pArr, pProf, profBytes.length, approx, applyOffset ? 1 : 0);
                if (!h) throw new Error(lastError());
                bytes = takeBytesHandle(h);
            } finally {
                if (pProf) ex.frame_wasm_free(pProf);
                ex.frame_wasm_free(pArr);
            }
            return unpackSpr1(bytes);
        },

        resolveCage(data, previous = null) {
            const cgr = packCgr1(data, previous);
            const pIn = allocBytes(cgr);
            let bytes;
            try {
                const h = ex.frame_wasm_cage_resolve(pIn, cgr.byteLength);
                if (!h) throw new Error(lastError());
                bytes = takeBytesHandle(h);
            } finally {
                ex.frame_wasm_free(pIn);
            }
            return unpackCgo1(bytes, data, previous);
        },

        translatedRingCells(data) {
            const cgr = packCgr1(data, null);
            const pIn = allocBytes(cgr);
            let bytes;
            try {
                const h = ex.frame_wasm_cage_translated_rings(pIn, cgr.byteLength);
                if (!h) throw new Error(lastError());
                bytes = takeBytesHandle(h);
            } finally {
                ex.frame_wasm_free(pIn);
            }
            if (bytes.byteLength === 4 && bytes[0] === 0x43 && bytes[1] === 0x47 && bytes[2] === 0x4e && bytes[3] === 0x30) {
                return null;
            }
            return unpackCgo1(bytes, data, null);
        },
    };

    function unpackSpr1(bytes) {
        const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 28 || dv.getUint32(0, true) !== 0x31525053) {
            throw new Error('Invalid SPR1 spline primitive response');
        }
        let off = 4;
        const version = dv.getUint32(off, true); off += 4;
        const angle = dv.getUint32(off, true); off += 4;
        const next = dv.getUint32(off, true); off += 4;
        const vCount = dv.getUint32(off, true); off += 4;
        const sCount = dv.getUint32(off, true); off += 4;
        const qCount = dv.getUint32(off, true); off += 4;
        const vertices = {};
        for (let i = 0; i < vCount; i++) {
            const idNum = dv.getUint32(off, true); off += 4;
            const x = dv.getFloat64(off, true); off += 8;
            const y = dv.getFloat64(off, true); off += 8;
            const z = dv.getFloat64(off, true); off += 8;
            vertices['v' + idNum.toString(36)] = [x, y, z];
        }
        const segments = {};
        const segSeq = new Array(sCount);
        for (let i = 0; i < sCount; i++) {
            const idNum = dv.getUint32(off, true); off += 4;
            const aNum = dv.getUint32(off, true); off += 4;
            const bNum = dv.getUint32(off, true); off += 4;
            const fl = bytes[off++];
            const hax = dv.getFloat64(off, true); off += 8;
            const hay = dv.getFloat64(off, true); off += 8;
            const haz = dv.getFloat64(off, true); off += 8;
            const hbx = dv.getFloat64(off, true); off += 8;
            const hby = dv.getFloat64(off, true); off += 8;
            const hbz = dv.getFloat64(off, true); off += 8;
            const id = 's' + idNum.toString(36);
            const seg = { id, a: 'v' + aNum.toString(36), b: 'v' + bNum.toString(36), ha: [hax, hay, haz], hb: [hbx, hby, hbz], sequence: '' };
            if (fl & 1) seg.soft = true;
            segments[id] = seg;
            segSeq[i] = seg;
        }
        const sequences = new Array(qCount);
        const segById = segments;
        for (let i = 0; i < qCount; i++) {
            const qNum = dv.getUint32(off, true); off += 4;
            const closed = bytes[off++] !== 0;
            const firstNum = dv.getUint32(off, true); off += 4;
            const segLen = dv.getUint32(off, true); off += 4;
            const qId = 'q' + qNum.toString(36);
            const segs = new Array(segLen);
            for (let j = 0; j < segLen; j++) {
                const sNum = dv.getUint32(off, true); off += 4;
                const sId = 's' + sNum.toString(36);
                segs[j] = sId;
                segById[sId].sequence = qId;
            }
            sequences[i] = { id: qId, segments: segs, closed, first: firstNum === 0xffffffff ? null : ('v' + firstNum.toString(36)) };
        }
        return { version, approximation: { angle }, next, vertices, segments, sequences, freeHandles: {} };
    }

    function packCgr1(data, previous) {
        const vEntries = Object.entries(data?.vertices || {});
        const sEntries = Object.entries(data?.segments || {});
        const seqs = Array.isArray(data?.sequences) ? data.sequences : [];
        const vIdx = new Map();
        const vIdBytes = new Array(vEntries.length);
        let size = 4 + 5 * 4 + 8 + 4 * 4;
        const prevKey = (previous && !previous.diagnostics?.coincidentSpans && typeof previous._selectionKey === 'string') ? previous._selectionKey : '';
        const prevBytes = prevKey ? textEncoder.encode(prevKey) : null;
        if (prevBytes) size += 4 + prevBytes.byteLength;
        for (let i = 0; i < vEntries.length; i++) {
            vIdx.set(vEntries[i][0], i);
            const b = textEncoder.encode(vEntries[i][0]);
            vIdBytes[i] = b;
            size += 4 + b.byteLength + 24;
        }
        const sIdx = new Map();
        for (let i = 0; i < sEntries.length; i++) {
            sIdx.set(sEntries[i][0], i);
            size += 4 + 4 + 1 + 8 + 48;
        }
        for (let i = 0; i < seqs.length; i++) {
            const q = seqs[i];
            size += 1 + 4 + 4 + (Array.isArray(q?.segments) ? q.segments.length : 0) * 4;
        }
        const buf = new Uint8Array(size);
        const dv = new DataView(buf.buffer);
        let off = 0;
        buf[off++] = 0x43; buf[off++] = 0x47; buf[off++] = 0x52; buf[off++] = 0x31; // "CGR1"
        const approx = Math.max(1, Math.round(+data?.approximation?.angle || 10));
        dv.setUint32(off, approx, true); off += 4;
        dv.setUint32(off, prevBytes ? 1 : 0, true); off += 4;
        dv.setUint32(off, vEntries.length, true); off += 4;
        dv.setUint32(off, sEntries.length, true); off += 4;
        dv.setUint32(off, seqs.length, true); off += 4;
        dv.setFloat64(off, 1e-7, true); off += 8;
        dv.setUint32(off, 16, true); off += 4;
        dv.setUint32(off, 0, true); off += 4;
        dv.setUint32(off, 0, true); off += 4;
        dv.setUint32(off, 0, true); off += 4;
        if (prevBytes) {
            dv.setUint32(off, prevBytes.byteLength, true); off += 4;
            buf.set(prevBytes, off); off += prevBytes.byteLength;
        }
        for (let i = 0; i < vEntries.length; i++) {
            const b = vIdBytes[i];
            dv.setUint32(off, b.byteLength, true); off += 4;
            buf.set(b, off); off += b.byteLength;
            const p = vEntries[i][1];
            const ok = Array.isArray(p) && p.length >= 3;
            dv.setFloat64(off, ok ? Number(p[0]) : NaN, true); off += 8;
            dv.setFloat64(off, ok ? Number(p[1]) : NaN, true); off += 8;
            dv.setFloat64(off, ok ? Number(p[2]) : NaN, true); off += 8;
        }
        for (let i = 0; i < sEntries.length; i++) {
            const s = sEntries[i][1] || {};
            const ai = vIdx.has(s.a) ? vIdx.get(s.a) : 0xffffffff;
            const bi = vIdx.has(s.b) ? vIdx.get(s.b) : 0xffffffff;
            dv.setUint32(off, ai, true); off += 4;
            dv.setUint32(off, bi, true); off += 4;
            const segApprox = s.approximation?.angle;
            const hasApprox = Number.isFinite(+segApprox) && +segApprox !== 0;
            buf[off++] = (s.boundary ? 1 : 0) | (s.soft ? 2 : 0) | (hasApprox ? 4 : 0);
            dv.setFloat64(off, hasApprox ? +segApprox : 0, true); off += 8;
            const ha = s.ha || [0, 0, 0], hb = s.hb || [0, 0, 0];
            const haOk = Array.isArray(ha) && ha.length >= 3;
            const hbOk = Array.isArray(hb) && hb.length >= 3;
            dv.setFloat64(off, haOk ? Number(ha[0]) : NaN, true); off += 8;
            dv.setFloat64(off, haOk ? Number(ha[1]) : NaN, true); off += 8;
            dv.setFloat64(off, haOk ? Number(ha[2]) : NaN, true); off += 8;
            dv.setFloat64(off, hbOk ? Number(hb[0]) : NaN, true); off += 8;
            dv.setFloat64(off, hbOk ? Number(hb[1]) : NaN, true); off += 8;
            dv.setFloat64(off, hbOk ? Number(hb[2]) : NaN, true); off += 8;
        }
        for (let i = 0; i < seqs.length; i++) {
            const q = seqs[i] || {};
            buf[off++] = q.closed ? 1 : 0;
            const fi = q.first !== null && q.first !== undefined && vIdx.has(q.first) ? vIdx.get(q.first) : 0xffffffff;
            dv.setUint32(off, fi, true); off += 4;
            const qSegs = Array.isArray(q.segments) ? q.segments : [];
            dv.setUint32(off, qSegs.length, true); off += 4;
            for (let j = 0; j < qSegs.length; j++) {
                dv.setUint32(off, sIdx.has(qSegs[j]) ? sIdx.get(qSegs[j]) : 0xffffffff, true); off += 4;
            }
        }
        return buf;
    }

    function unpackCgo1(bytes, data, previous) {
        const segIds = Object.keys(data?.segments || {});
        const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 10 || dv.getUint32(0, true) !== 0x314f4743) {
            throw new Error('Invalid CGO1 cage resolve response');
        }
        let off = 4;
        const statusCode = bytes[off++];
        const flags = bytes[off++];
        const keyLen = dv.getUint32(off, true); off += 4;
        const selectionKey = keyLen ? textDecoder.decode(bytes.subarray(off, off + keyLen)) : '';
        off += keyLen;
        if (flags & 2) {
            return { ...previous, diagnostics: { ...previous.diagnostics, selectionReused: true, searchNodes: 0 } };
        }
        const readCells = () => {
            const count = dv.getUint32(off, true); off += 4;
            const out = new Array(count);
            for (let i = 0; i < count; i++) {
                const id = dv.getUint32(off, true); off += 4;
                const fl = bytes[off++];
                const sides = dv.getUint32(off, true); off += 4;
                const area = dv.getFloat64(off, true); off += 8;
                const lc = dv.getUint32(off, true); off += 4;
                const loops = new Array(lc);
                for (let j = 0; j < lc; j++) {
                    const rc = dv.getUint32(off, true); off += 4;
                    const lp = new Array(rc);
                    for (let k = 0; k < rc; k++) {
                        const eIdx = dv.getUint32(off, true); off += 4;
                        const rev = bytes[off++] !== 0;
                        lp[k] = { edge: segIds[eIdx], reversed: rev };
                    }
                    loops[j] = lp;
                }
                const cell = { id, planar: (fl & 1) !== 0, sides, area: (fl & 2) ? area : ((flags & 8) ? undefined : null), loops };
                out[i] = cell;
            }
            return out;
        };
        const readSegList = () => {
            const count = dv.getUint32(off, true); off += 4;
            const out = new Array(count);
            for (let i = 0; i < count; i++) { out[i] = segIds[dv.getUint32(off, true)]; off += 4; }
            return out;
        };
        const fills = readCells();
        const discarded = readCells();
        const shell = readCells();
        const boundaryEdges = readSegList();
        const unusedEdges = readSegList();
        const ringHardEdges = readSegList();
        const present = dv.getUint32(off, true); off += 4;
        const dflags = dv.getUint32(off, true); off += 4;
        const rLen = dv.getUint32(off, true); off += 4;
        const reason = rLen ? textDecoder.decode(bytes.subarray(off, off + rLen)) : ''; off += rLen;
        const maxCandidateSides = dv.getUint32(off, true); off += 4;
        const planes = dv.getUint32(off, true); off += 4;
        const planarRegions = dv.getUint32(off, true); off += 4;
        const planarHoles = dv.getUint32(off, true); off += 4;
        const cycleVisits = dv.getUint32(off, true); off += 4;
        const internalPlanarPartitionsSkipped = dv.getUint32(off, true); off += 4;
        const candidates = dv.getUint32(off, true); off += 4;
        const searchNodes = dv.getUint32(off, true); off += 4;
        const improvingSolutions = dv.getUint32(off, true); off += 4;
        const score = dv.getFloat64(off, true); off += 8;
        const ignoredAmbiguousCells = dv.getUint32(off, true); off += 4;
        const independentSearches = dv.getUint32(off, true); off += 4;
        const unresolvedBoundary = readSegList();
        const eulerCharacteristic = dv.getInt32(off, true); off += 4;
        const components = dv.getUint32(off, true); off += 4;
        const pinchedVertices = dv.getUint32(off, true); off += 4;
        const genus = dv.getFloat64(off, true); off += 8;
        const coincidentSpans = dv.getUint32(off, true); off += 4;

        const diagnostics = (dflags & (1 << 12)) ? {
            translatedRings: true,
            components,
            genus,
            eulerCharacteristic,
            vertexManifold: true,
            cycleSearchComplete: true,
            selectionSearchComplete: true,
            candidateCapReached: false,
            ambiguousSelection: false,
            unresolvedBoundary: [],
            pinchedVertices: 0,
            planarRule: 'even-odd',
            supportedSides: [2, 3, 4, 5],
            planarSideLimit: null,
        } : {
            geometricIntersectionCheck: (dflags & (1 << 0)) !== 0,
            externalShellValidator: (dflags & (1 << 1)) !== 0,
            guarantee: 'combinatorial-only',
            maxCandidateSides,
            supportedSides: [2, 3, 4, 5],
            planarSideLimit: null,
        };
        if (!(dflags & (1 << 12))) {
            if (present & (1 << 0)) diagnostics.reason = reason;
            if (present & (1 << 1)) diagnostics.planes = planes;
            if (present & (1 << 2)) diagnostics.planarRegions = planarRegions;
            if (present & (1 << 3)) diagnostics.planarHoles = planarHoles;
            if (present & (1 << 4)) diagnostics.planarRule = 'even-odd';
            if (present & (1 << 5)) diagnostics.cycleVisits = cycleVisits;
            if (present & (1 << 6)) diagnostics.cycleSearchComplete = (dflags & (1 << 2)) !== 0;
            if (dflags & (1 << 3)) diagnostics.planarCycleShortcut = true;
            if (present & (1 << 7)) diagnostics.internalPlanarPartitionsSkipped = internalPlanarPartitionsSkipped;
            if (present & (1 << 8)) diagnostics.candidates = candidates;
            if (present & (1 << 9)) diagnostics.candidateCapReached = (dflags & (1 << 4)) !== 0;
            if (present & (1 << 10)) diagnostics.searchNodes = searchNodes;
            if (present & (1 << 11)) diagnostics.selectionSearchComplete = (dflags & (1 << 5)) !== 0;
            if (present & (1 << 12)) diagnostics.improvingSolutions = improvingSolutions;
            if (present & (1 << 13)) diagnostics.score = score;
            else if (present & (1 << 11)) diagnostics.score = null;
            if (present & (1 << 14)) diagnostics.ambiguousSelection = (dflags & (1 << 6)) !== 0;
            if (dflags & (1 << 7)) diagnostics.forcedSelection = true;
            if (dflags & (1 << 8)) diagnostics.searchLimited = true;
            if (ignoredAmbiguousCells) diagnostics.ignoredAmbiguousCells = ignoredAmbiguousCells;
            if (independentSearches) diagnostics.independentSearches = independentSearches;
            if (dflags & (1 << 9)) diagnostics.partial = true;
            if (dflags & (1 << 10)) diagnostics.selectionReused = true;
            if (present & (1 << 15)) diagnostics.unresolvedBoundary = unresolvedBoundary;
            if (present & (1 << 16)) diagnostics.eulerCharacteristic = eulerCharacteristic;
            if (present & (1 << 17)) diagnostics.components = components;
            if (present & (1 << 18)) diagnostics.pinchedVertices = pinchedVertices;
            if (present & (1 << 19)) diagnostics.vertexManifold = (dflags & (1 << 11)) !== 0;
            if (present & (1 << 20)) diagnostics.genus = genus;
            if (!(present & (1 << 20)) && (present & (1 << 15))) diagnostics.genus = null;
            if (!(present & (1 << 16)) && (present & (1 << 15))) diagnostics.eulerCharacteristic = null;
            if (coincidentSpans) diagnostics.coincidentSpans = coincidentSpans;
        }
        const status = statusCode === 2 ? 'closed-candidate' : statusCode === 1 ? 'surface-open' : 'unresolved';
        const result = {
            sourceClosed: (flags & 1) !== 0,
            status,
            fills,
            holes: [],
            discarded,
            shell,
            boundaryEdges,
            unusedEdges,
            diagnostics,
        };
        if (selectionKey) result._selectionKey = selectionKey;
        if (flags & 4) result.ringHardEdges = ringHardEdges;
        else if (dflags & (1 << 12)) result.ringHardEdges = null;
        return result;
    }

    let splineRawPtr = 0, splineCpPtr = 0, splineDensPtr = 0, splineTPtr = 0, splineFlagsPtr = 0, splineCap = 0;
    function ensureSplineScratch(minCap) {
        if (splineRawPtr && minCap <= splineCap) return;
        const cap = Math.max(512, splineCap * 2, minCap);
        const total = 12 * 8 + 16 * 8 + cap * 8 + cap + 16;
        const raw = ex.frame_wasm_alloc(total);
        if (!raw) throw new Error('WASM OOM');
        if (splineRawPtr) ex.frame_wasm_free(splineRawPtr);
        splineRawPtr = raw;
        splineCpPtr = (raw + 7) & ~7;
        splineDensPtr = splineCpPtr + 12 * 8;
        splineTPtr = splineDensPtr + 16 * 8;
        splineFlagsPtr = splineTPtr + cap * 8;
        splineCap = cap;
    }

    return api;
}

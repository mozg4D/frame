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
    };

    return api;
}

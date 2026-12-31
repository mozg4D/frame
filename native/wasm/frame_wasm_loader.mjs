// Zero-dependency ESM loader for Frame standalone WASM cores (works in Browser, Web Workers & Node.js).
// Reads TypedArray views directly from WASM linear memory and releases C++ handles deterministically.

function readFrameUvStats(ex,takeBytes,uv,triCount,counts){
  const cells=counts!=null,width=cells?8:4;
  if(!ArrayBuffer.isView(uv)||uv.constructor.name!==(cells?'Float64Array':'Float32Array')||
     (cells?uv.length%2||!ArrayBuffer.isView(counts)||counts.constructor.name!=='Uint32Array':
      !Number.isInteger(triCount)||triCount<0||triCount*6>uv.length))throw Error('Invalid UV stats input');
  const n=cells?uv.length:triCount*6,m=counts?.length||0,heap=ex.memory.buffer;
  // A live WASM input keeps its byte offset through memory growth. Stage only external views.
  if(uv.buffer===heap&&!uv.byteOffset)uv=uv.slice(0,n);
  if(counts?.buffer===heap&&!counts.byteOffset)counts=counts.slice();
  const u=uv.buffer===heap?uv.byteOffset:0,c=counts?.buffer===heap?counts.byteOffset:0;
  const bytes=u?0:n*width,total=bytes+(c?0:m*4);
  if(total>0xffffffff)throw Error('UV stats input exceeds WASM memory');
  const p=total?ex.frame_wasm_alloc(total)>>>0:0;
  if(total&&!p)throw Error('Frame WASM OOM');
  try{
    if(bytes)new Uint8Array(ex.memory.buffer,p,bytes).set(new Uint8Array(uv.buffer,uv.byteOffset,bytes));
    if(m&&!c)new Uint32Array(ex.memory.buffer,p+bytes,m).set(counts);
    const h=cells?ex.frame_wasm_uv_cell_stats(u||p,n/2,c||p+bytes,m):ex.frame_wasm_uv_stats(u||p,triCount);
    return takeBytes(h,raw=>{
      const f=new Float64Array(raw.buffer,raw.byteOffset,9);
      return {bounds:{min:[f[1],f[2]],max:[f[3],f[4]]},uvArea:f[5],flippedCount:f[6],outOfUnitRangeCount:f[7],islandCount:f[8]};
    });
  }finally{if(p)ex.frame_wasm_free(p);}
}

function createFrameFastPatch(begin,lastErr,takeBytes,stats,patchBytes=()=>0,patchBinding=()=>0){
  function organicPatchFits(n,cells=1,edges=4,vertices=4,uv=false,bytes=patchBytes(),binding=patchBinding()){
    return !!begin().frame_wasm_fast_patch_admit_v1(n,cells,edges,vertices,+uv,bytes,binding);
  }
  function ids(list){
    const result=new Map();
    for(let i=0;i<list.length;i++)result.set(list[i],i);
    return result;
  }
  // A WASM allocation detaches earlier views of the same memory. Other inputs stay borrowed.
  const stable=(a,heap)=>heap&&a?.buffer===heap?a.slice():a;
  function encode(data,fills,opts,target,heap){
    const cageVertIds=opts.cageVertIds||Object.keys(data.vertices);
    const cageEdgeIds=opts.cageEdgeIds||Object.keys(data.segments);
    const vertMap=opts.vertMap||ids(cageVertIds);
    const edgeMap=opts.edgeMap||ids(cageEdgeIds);
    const seqs=Array.isArray(data.sequences)?data.sequences:[];
    const seqMap=new Map();
    for(let i=0;i<seqs.length;i++)seqMap.set(seqs[i].id,i);
    const Vcage=cageVertIds.length,Ecage=cageEdgeIds.length,fillList=fills||[],Fcage=fillList.length;
    const organic=opts.mode==='organic'||(opts.mode!=='cad'&&opts.subdiv>0);
    const subdiv=opts.subdiv??(organic?6:0);
    if(!Number.isInteger(subdiv)||subdiv<0||subdiv>0xffffffff||
        organic&&!organicPatchFits(subdiv,Fcage,Ecage,Vcage,!!opts.patchUV,opts.bytes,opts.binding))
      throw RangeError('Organic subdivision exceeds index or memory capacity');
    const lodScale=opts.lodScale>0?opts.lodScale:1;
    const patchUV=opts.patchUV||null,hasPatchUv=!!patchUV;
    const ringEdges=opts.ringEdges,hasRingEdges=ringEdges!=null;
    const reuse=opts.reuse;
    const flags=(organic?1:0)|(hasPatchUv?2:0)|(hasRingEdges?4:0)|(opts.cacheParameters?8:0)|(reuse?16:0)|(opts.captureSubdivKey?32:0);
    let totalBytes=48+Vcage*24+Ecage*72;
    const seqSegs=new Array(seqs.length);
    for(let i=0;i<seqs.length;i++){
      const segIds=seqs[i].segments||[],mapped=[];
      for(let j=0;j<segIds.length;j++){const idx=edgeMap.get(segIds[j]);if(idx!==undefined)mapped.push(idx);}
      seqSegs[i]=mapped;totalBytes+=8+mapped.length*4;
    }
    for(let fi=0;fi<Fcage;fi++){
      const loops=fillList[fi].loops||[];totalBytes+=12;
      for(let li=0;li<loops.length;li++)totalBytes+=4+loops[li].length*8;
    }
    let uvEntries=null;
    if(hasPatchUv){
      uvEntries=new Array(Fcage);
      for(let fi=0;fi<Fcage;fi++){
        const fill=fillList[fi];
        const entry=patchUV.byIndex?.[fi]??patchUV.byKey?.get(fill.edgeKey??
          [...new Set(fill.loops.flatMap(l=>l.map(r=>r.edge)))].sort().join('|'))??null;
        uvEntries[fi]=entry&&entry.length?entry:null;
        totalBytes+=4+(uvEntries[fi]?uvEntries[fi].length*16:0);
      }
    }
    const ringIndices=[];
    if(hasRingEdges){
      for(const id of ringEdges){const idx=edgeMap.get(id);if(idx!==undefined)ringIndices.push(idx);}
      totalBytes+=ringIndices.length*4;
    }
    // FPP1 writes the old knot count in place of the offsets length. Offsets
    // share the subdivision count. Only the parameter row stores Float64s.
    let rows;
    if(reuse){
      const lod=reuse.lod,row=v=>stable(v,heap)||[];
      rows=[row(reuse.jobs?.edges),row(reuse.jobs?.cells),row(lod?.edgeSubdivs),row(lod?.edgeVertOffset),
        row(lod?.parameters),row(lod?.patchHardEdges),row(lod?.incidence?.starts),row(lod?.incidence?.cells)];
      if(rows[2].length!==rows[3].length)throw RangeError('Incomplete FastPatch reuse rows');
      totalBytes+=32+rows[4].length*4;
      for(const r of rows)totalBytes+=r.length*4;
    }
    let held;
    if(heap){
      const pin=v=>{if(v?.buffer===heap)(held??=new Map()).set(v,[v[0],v[1],v[2]]);};
      for(const id of cageVertIds)pin(data.vertices[id]);
      for(const id of cageEdgeIds){const e=data.segments[id];pin(e.ha);pin(e.hb);}
      if(uvEntries)for(const entry of uvEntries)if(entry)for(const p of entry)pin(p);
    }
    const bytes=target?target(totalBytes):new Uint8Array(packetSize(totalBytes));
    const w=new Uint32Array(bytes.buffer,bytes.byteOffset,totalBytes/4);
    // The fixed-size prefix is 8-byte aligned. UV and cached knot rows after
    // variable-length sequences may be aligned to only four bytes.
    const f=new Float64Array(bytes.buffer,bytes.byteOffset,6+3*Vcage+9*Ecage);
    let o=0;
    w[o++]=0x31505046;w[o++]=flags;w[o++]=subdiv;
    w[o++]=Vcage;w[o++]=Ecage;w[o++]=seqs.length;
    w[o++]=Fcage;w[o++]=ringIndices.length;
    f[4]=+(data.approximation?.angle??10)||10;f[5]=lodScale;
    let j=6;
    for(let i=0;i<Vcage;i++){
      const row=data.vertices[cageVertIds[i]],p=held?.get(row)??row;
      f[j++]=p[0];f[j++]=p[1];f[j++]=p[2];
    }
    o=j*2;
    for(let i=0;i<Ecage;i++){
      const e=data.segments[cageEdgeIds[i]],angle=e.approximation?.angle;
      const ha=held?.get(e.ha)??e.ha??[0,0,0],hb=held?.get(e.hb)??e.hb??[0,0,0];
      w[o++]=vertMap.get(e.a);w[o++]=vertMap.get(e.b);
      w[o++]=e.sequence===undefined?0xffffffff:seqMap.get(e.sequence)??0xffffffff;w[o++]=+(angle!=null);
      j=o/2;
      f[j++]=+angle||0;
      f[j++]=ha[0];f[j++]=ha[1];f[j++]=ha[2];
      f[j++]=hb[0];f[j++]=hb[1];f[j++]=hb[2];
      o=j*2;
    }
    const d=hasPatchUv||reuse?new DataView(bytes.buffer,bytes.byteOffset,totalBytes):null;
    for(let i=0;i<seqs.length;i++){
      const mapped=seqSegs[i];w[o++]=seqs[i].closed?1:0;w[o++]=mapped.length;
      for(let j=0;j<mapped.length;j++){w[o++]=mapped[j];}
    }
    for(let fi=0;fi<Fcage;fi++){
      const fill=fillList[fi],gridKind=fill.grid==='lathe'?2:fill.grid?1:0,loops=fill.loops||[];
      w[o++]=gridKind;w[o++]=fill.planar?1:0;w[o++]=loops.length;
      for(let li=0;li<loops.length;li++){
        const loop=loops[li];w[o++]=loop.length;
        for(let ri=0;ri<loop.length;ri++){const r=loop[ri];w[o++]=edgeMap.get(r.edge);w[o++]=r.reversed?1:0;}
      }
    }
    if(hasPatchUv){
      for(let fi=0;fi<Fcage;fi++){
        const entry=uvEntries[fi],n=entry?entry.length:0;w[o++]=n;
        for(let k=0;k<n;k++){const p=held?.get(entry[k])??entry[k];d.setFloat64(4*o,p[0],true);o+=2;d.setFloat64(4*o,p[1],true);o+=2;}
      }
    }
    if(hasRingEdges){w.set(ringIndices,o);o+=ringIndices.length;}
    if(rows){
      for(let i=0;i<rows.length;i++)w[o++]=i===3?reuse.lod?.knotCount||0:rows[i].length;
      for(let i=0;i<rows.length;i++){
        const r=rows[i];
        if(i===4)for(let j=0;j<r.length;j++){d.setFloat64(4*o,r[j],true);o+=2;}
        else{w.set(r,o);o+=r.length;}
      }
    }
    return {bytes,cageVertIds,cageEdgeIds,edgeMap,vertMap};
  }

  function packetSize(size){
    if(!Number.isSafeInteger(size)||size>0xffffffff)throw RangeError('FastPatch input exceeds WASM address space');
    return size;
  }
  function allocate(ex,size){
    const ptr=ex.frame_wasm_alloc(packetSize(size)||4);
    if(!ptr)throw Error('Frame WASM OOM');
    return ptr;
  }

  function fastPatchWirePack(indices,pairs,refs){
    const ex=begin(),mem=ex.memory;
    if(stats)stats.fastPatchPacks++;
    const i=indices.length,p=pairs.length;
    if(i%3||p%2||refs.length!==p)throw RangeError('Incomplete FastPatch wire rows');
    indices=stable(indices,mem.buffer);pairs=stable(pairs,mem.buffer);refs=stable(refs,mem.buffer);
    const ptr=allocate(ex,4*(i+2*p));
    let h=0;
    try{
      const words=new Uint32Array(mem.buffer,ptr,i+2*p);
      words.set(indices);words.set(pairs,i);words.set(refs,i+p);
      h=ex.frame_wasm_fast_patch_wire_pack(ptr,i/3,ptr+i*4,ptr+(i+p)*4,p/2);
      if(!h)throw Error(lastErr());
      const hp=ex.frame_wasm_fast_patch_wire_header(h);
      if(!hp)throw Error('Invalid WASM FastPatch wire header');
      const d=new DataView(mem.buffer,hp,40);
      const word=i=>d.getUint32(i*4,true);
      const row=(i,n)=>new Uint32Array(mem.buffer,word(i),n).slice();
      return {uniqueEdges:word(0),lines:row(5,word(0)*2),triWireFlags:row(6,word(1)),
        wireMasks:row(7,word(2)),lineStream:row(8,word(3)),cageSubEdges:row(9,word(4)*3)};
    }finally{
      if(h)ex.frame_wasm_fast_patch_wire_free(h);
      ex.frame_wasm_free(ptr);
    }
  }

  // Temporary packets go straight into the current linear memory. The public packer owns its bytes.
  function withPacket(ex,data,fills,opts,run,extra=0){
    let ptr=0;
    try{
      const packed=encode(data,fills,opts,size=>{
        ptr=allocate(ex,size+extra);
        return new Uint8Array(ex.memory.buffer,ptr,size);
      },ex.memory.buffer);
      return run(ptr,packed.bytes.byteLength,packed);
    }finally{if(ptr)ex.frame_wasm_free(ptr);}
  }

  function compileFastPatchTopology(data,resolvedCells,optsOrN=0,patchUVArg=null){
    const ex=begin(),mem=ex.memory;
    if(stats){stats.fastPatchPlans++;stats.fastPatchPacks++;}
    const opts=optsOrN&&typeof optsOrN==='object'?optsOrN:{subdiv:optsOrN};
    const bytes=opts.bytes??patchBytes(),binding=opts.binding??patchBinding();
    return withPacket(ex,data,resolvedCells.fills,{mode:opts.mode,subdiv:opts.subdiv??opts.fsubdiv,
      lodScale:opts.lodScale,patchUV:opts.patchUV??patchUVArg,ringEdges:opts.ringEdges,
      cacheParameters:opts.cacheParameters,captureSubdivKey:opts.captureSubdivKey,reuse:opts.reuse,bytes,binding},
      (pIn,length,packed)=>{
      const h=ex.frame_wasm_fast_patch_compile(pIn,length,bytes,binding);
      if(!h)throw Error(lastErr());
      try{
        const hp=ex.frame_wasm_fast_patch_plan_header(h);if(!hp)throw Error('Invalid WASM FastPatch plan header');
        const d=new DataView(mem.buffer);let o=hp;
        const u32=()=>{const x=d.getUint32(o,true);o+=4;return x;};
        // Read WasmFastPatchPlanHeader in wire order. Borrow rows converted here,
        // copy only arrays that survive release of the native plan.
        const mode=u32()===1?'organic':'cad',subdiv=u32(),rawSubdiv=u32(),maxEdgeSubdiv=u32(),flags=u32();
        const vertexCount=u32(),boundaryVertCount=u32(),triangleCount=u32(),aliasCount=u32();
        const gpuCellCount=u32(),uniqueEdges=u32(),knotCount=u32(),base=u32(),virtual=u32(),fills=u32();
        const hard=u32(),defs=u32(),tasks=u32(),masks=u32(),stream=u32(),subEdges=u32();
        const starts=u32(),cells=u32(),offsets=u32(),uvLen=u32(),paramsLen=u32();
        const view=n=>new Uint32Array(mem.buffer,u32(),n),copy=n=>view(n).slice();
        const virt=view(virtual*2),edgeEndpoints=copy((base+virtual)*2);
        const edgeSubdivs=copy(base),edgeVertOffset=copy(base),patchHardEdges=copy(hard);
        const cellDefs=copy(defs),aliasTasks=copy(tasks),indices=copy(triangleCount*3),renderIndices=copy(triangleCount*3);
        const lines=copy(uniqueEdges*2),wireMasks=copy(masks),triWireFlags=copy(triangleCount),lineStream=copy(stream);
        const refs=view(subEdges*3),faces=view(fills*2),ranges=view(fills*2);
        const incidence=flags&2?{starts:copy(starts),cells:copy(cells),offsets:copy(offsets)}:null;
        if(!incidence)o+=12;
        const uvPtr=u32(),paramsPtr=u32(),codes=u32();
        const lodScale=d.getFloat64(o,true),avgPatchSize=d.getFloat64(o+8,true);
        const {cageVertIds,edgeMap}=packed,cageEdgeIds=virtual?packed.cageEdgeIds.slice():packed.cageEdgeIds;
        for(let i=0;i<virt.length;i+=2)cageEdgeIds.push([cageVertIds[virt[i]],cageVertIds[virt[i+1]]]);
        const cageSubEdgeRefs=[],faceRanges=new Array(fills),cellRanges=new Array(fills);
        for(let i=0;i<refs.length;i+=3)cageSubEdgeRefs.push(refs[i],[packed.cageEdgeIds[refs[i+1]],refs[i+2]]);
        for(let i=0;i<fills;i++){
          faceRanges[i]=[faces[2*i],faces[2*i+1]];
          cellRanges[i]=[ranges[2*i],ranges[2*i+1]];
        }
        return {
          mode,subdiv,rawSubdiv,lodScale,maxEdgeSubdiv,closed:!!(flags&1),
          vertexCount,boundaryVertCount,triangleCount,aliasCount,gpuCellCount,uniqueEdges,avgPatchSize,
          cageVertIds,cageEdgeIds,edgeMap,edgeEndpoints,edgeSubdivs,edgeVertOffset,patchHardEdges,
          cellDefs,aliasTasks,knotCount,incidence,parameters:flags&8?new Float64Array(mem.buffer,paramsPtr,paramsLen).slice():null,
          ...(codes?{cellCodes:new Uint8Array(mem.buffer,codes,fills).slice()}:{}),
          indices,renderIndices,lines,wireMasks,triWireFlags,cageSubEdgeRefs,lineStream,
          faceRanges,cellRanges,uv:flags&4?new Float32Array(mem.buffer,uvPtr,uvLen).slice():null
        };
      }finally{ex.frame_wasm_fast_patch_plan_free(h);}
    });
  }

  function fastPatchHardEdges(data,fills,edgeMap,edgeSubdivs,edgeVertOffset,edgeEndpoints,partial=null){
    const ex=begin();
    if(stats)stats.fastPatchPlans++;
    const n=edgeSubdivs.length,cageEdgeIds=new Array(n);
    if(edgeVertOffset.length<n||edgeEndpoints.length<2*n)throw RangeError('Incomplete FastPatch edge table');
    const heap=ex.memory.buffer;
    edgeSubdivs=stable(edgeSubdivs,heap);edgeVertOffset=stable(edgeVertOffset,heap);edgeEndpoints=stable(edgeEndpoints,heap);
    for(const [id,i] of edgeMap)if(i<n)cageEdgeIds[i]=id;
    return withPacket(ex,data,fills,{mode:'cad',cageEdgeIds,edgeMap,reuse:partial},(pIn,length)=>{
      const row=pIn+length,words=new Uint32Array(ex.memory.buffer,row,n*4);
      words.set(edgeSubdivs);
      words.set(edgeVertOffset.length===n?edgeVertOffset:edgeVertOffset.slice(0,n),n);
      words.set(edgeEndpoints.length===2*n?edgeEndpoints:(edgeEndpoints.subarray?.(0,2*n)??edgeEndpoints.slice(0,2*n)),2*n);
      const raw=takeBytes(ex.frame_wasm_fast_patch_hard_edges(pIn,length,row,n,row+n*8,row+n*4));
      return new Uint32Array(raw.buffer,raw.byteOffset,raw.byteLength/4);
    },n*16);
  }

  function fastPatchSubdivKey(data,fills,hasPatchUv=false,prior=null){
    const ex=begin();
    const {edgeSubdivs:counts,edgeVertOffset,knotCount}=prior||{};
    const reuse=knotCount?{lod:{edgeSubdivs:counts,edgeVertOffset,knotCount}}:null;
    return withPacket(ex,data,fills||[],{mode:'cad',reuse,patchUV:hasPatchUv?{}:null},(pIn,length,packed)=>{
      const raw=takeBytes(ex.frame_wasm_fast_patch_subdiv_key(pIn,length));
      const edgeCount=packed.cageEdgeIds.length,fillCount=fills?fills.length:0;
      const edgeSubdivs=new Uint32Array(raw.buffer,raw.byteOffset,edgeCount).slice();
      const cellCodes=raw.slice(edgeCount*4,edgeCount*4+fillCount);
      const start=Math.ceil((edgeCount*4+fillCount)/8)*8;
      if(!reuse||raw.byteLength<=start)return {edgeSubdivs,cellCodes};
      // Only crease pairs survive publication. Release the transient knot rows with the packet.
      const parameters=new Float64Array(raw.buffer,raw.byteOffset+start,knotCount);
      const patchHardEdges=new Uint32Array(raw.buffer,parameters.byteOffset+parameters.byteLength).slice();
      return {edgeSubdivs,cellCodes,parameters,patchHardEdges};
    });
  }
  return {fastPatchWirePack,packFastPatchInput:(data,fills,opts={})=>encode(data,fills,opts),organicPatchFits,
    compileFastPatchTopology,fastPatchHardEdges,fastPatchSubdivKey};
}

function createFramePrimitives(te, td, unpackSpr1, unpackSgo1) {
    const profile = {square:1, circle:2, polyhedron:3, helix:4, gear:5, pulley:6, text:7};
    const solid = {cube:1, cylinder:2, tube:3, sphere:4, capsule:5, nut:6, washer:7, bolt:8};
    function angle(p) {
        const raw = Number.isFinite(+p.approximation) ? +p.approximation :
            Number.isFinite(+p['angle approximation']) ? +p['angle approximation'] :
            Number.isFinite(+p.subdivs) ? 360 / Math.max(3, +p.subdivs) : 10;
        return Math.max(1, Math.min(180, Math.round(raw)));
    }
    const number = v => Number.isFinite(+v) ? +v : 0;
    // A single allocation holds the Float64 fields followed by the two UTF-8 strings.
    function invoke(ex, take, values, label, size, run) {
        const a = label ? te.encode(label) : null, b = size ? te.encode(size) : null;
        const n = a?.byteLength || 0, m = b?.byteLength || 0, bytes = values.length * 8 + n + m;
        const ptr = bytes <= 0xffffffff ? ex.frame_wasm_alloc(bytes || 1) >>> 0 : 0;
        if (!ptr) throw Error('Frame WASM OOM');
        try {
            const t = ptr + values.length * 8, s = t + n, buffer = ex.memory.buffer;
            if (values.length) new Float64Array(buffer, ptr, values.length).set(values);
            if (n) new Uint8Array(buffer, t, n).set(a);
            if (m) new Uint8Array(buffer, s, m).set(b);
            return take(run(ptr, n ? t : 0, n, m ? s : 0, m));
        } finally { ex.frame_wasm_free(ptr); }
    }
    return {
        splinePrimitive(ex, take, type, params, offset) {
            const kind = profile[type], p = params || {}, text = type === 'text';
            if (!Number.isInteger(kind)) throw Error('Unsupported spline primitive type: ' + type);
            const fields = [
                text ? p.textHeight ?? p['text height'] : p.w ?? p['side 1'], p.h ?? p['side 2'],
                p.diameter, p.faces, p.startDiameter ?? p['start diameter'], p.endDiameter ?? p['end diameter'],
                p.turns, p.pitch, p.teeth, p.module, p.boreDiameter ?? p['bore diameter']
            ].map(number);
            const label = text ? String(p.text ?? 'Text') : String(p.profile || 'GT2');
            return unpackSpr1(invoke(ex, take, fields, label, '', (v, t, n) =>
                ex.frame_wasm_spline_primitive(kind, v, t, n, angle(p), +!!offset)));
        },
        hardwareAutoName(ex, take, type, params) {
            const kind = solid[type], p = params || {};
            if (!(kind >= 6)) return null;
            return td.decode(invoke(ex, take, [], String(p.type ?? ''), String(p.size ?? ''), (_, t, n, s, m) =>
                ex.frame_wasm_hardware_auto_name(kind, t, n, s, m, Number(p.length) || 0)));
        },
        paramSolidCage(ex, take, type, params, offset, resolve) {
            const kind = solid[type], p = params || {};
            if (!Number.isInteger(kind)) throw Error('Unsupported parametric solid type: ' + type);
            const fields = [
                p.sizeX ?? p['size x'] ?? p.size, p.sizeY ?? p['size y'] ?? p.size, p.sizeZ ?? p['size z'] ?? p.size,
                p.diameter, p.d1 ?? p['outer diameter'], p.d2 ?? p['inner diameter'],
                type === 'capsule' ? p.cylinderHeight ?? p['cylinder height'] ?? p.height : p.height,
                p.totalHeight ?? p['total height'], p.length, angle(p)
            ].map(number);
            const label = String((type === 'nut' ? p.kind : p.standard) || p.type || '');
            const flags = (offset ? 1 : 0) | (resolve ? 2 : 0);
            return unpackSgo1(invoke(ex, take, fields, label, String(p.size || ''), (v, t, n, s, m) =>
                ex.frame_wasm_param_solid_cage(kind, v, t, n, s, m, flags)));
        }
    };
}

function readFrameHardware(ex, mem) {
  const header = ex.frame_wasm_hardware_catalog_v1();
  const h = new Uint32Array(mem.buffer, header, 10), d = new DataView(mem.buffer);
  const bytes = new Uint8Array(mem.buffer), td = new TextDecoder(), tokens = new Map();
  function text(ptr, reusable = false) {
    const value = td.decode(bytes.subarray(ptr, bytes.indexOf(0, ptr)));
    if (reusable) tokens.set(value, ptr);
    return value;
  }
  const boltLabels = {}, bolts = {}, nuts = {}, washers = {}, nutTypes = [], washerTypes = [], carPaintPresets = {};
  const names = {
    hex:["d","s","h"], nyloc:["d","s","h","m"], high:["d","s","h"], flange:["d","s","h","flange","c"],
    rivet:["d","body","L","head","K","hole"], rivet_csk:["d","body","L","head","K","hole"],
    insert:["d","body","flange","h"], tslide:["slot","d","w","l","h","h1","crown","bevel"],
    tswivel:["slot","d","w","l","h","h1"], DIN125:["id","od","t"], DIN9021:["id","od","t"],
    DIN6797J:["id","od","t","e","teeth"], DIN127A:["id","od","b","t","h"]
  };
  const groups = [[], [], []];
  for (let g = 0; g < 3; ++g) {
    for (let i = 0; i < h[g*2+1]; ++i) {
      const base = h[g*2] + i*40, f = new Uint32Array(mem.buffer, base, 10);
      const code = text(f[0], true), label = f[1] && text(f[1], true);
      const sizes = [], rows = {}, lengths = {};
      groups[g].push({code, sizes, rows, lengths});
      if (g === 2) {
        boltLabels[code] = label;
        const bolt = bolts[code] = {label, head:text(f[5]), drive:text(f[6])};
        const angle = d.getFloat64(base+32, true);
        if (angle) bolt.angle = angle;
        if (f[7]) bolt.point = true;
        bolt.rows = rows;
        bolt.lengths = lengths;
      } else {
        (g ? washers : nuts)[code] = rows;
        if (label) (g ? washerTypes : nutTypes)[f[4]] = label;
      }
      const series = new Uint32Array(mem.buffer, f[2], f[3]*4);
      for (let j = 0; j < series.length; j += 4) {
        const key = text(series[j], true), start = series[j+1]+8;
        sizes.push(key);
        if (g === 2) {
          rows[key] = Array.from(new Float64Array(mem.buffer, start, 6));
          lengths[key] = Array.from(new Float64Array(mem.buffer, series[j+2], series[j+3]));
        } else {
          const fields = names[code], row = rows[key] = {};
          for (let k = 0; k < fields.length; ++k) {
            const pos = start + k*8;
            row[fields[k]] = fields[k] === "teeth" ? d.getUint32(pos, true) : d.getFloat64(pos, true);
          }
        }
      }
    }
  }
  for (let i = 0; i < h[7]; ++i) {
    const base = h[6] + i*16;
    carPaintPresets[text(d.getUint32(base, true))] = Array.from(new Float32Array(mem.buffer, base+4, 3));
  }
  text(h[8], true);
  text(h[9], true);
  const catalogue = {boltLabels, bolts, nuts, washers, nutTypes, washerTypes, carPaintPresets};

  // The finite catalogue uses ASCII names. Reuse their static WASM addresses.
  // Unknown labels are absent. C++ owns normalization, fallback and tie order.
  function select(kind, type, size, length, update = null) {
    const t = tokens.get(type) || 0, s = tokens.get(size) || 0;
    const ptr = ex.frame_wasm_hardware_choice_v1(kind, t, t ? type.length : 0, s, s ? size.length : 0, Number(length));
    if (!ptr) throw Error("Invalid hardware selection");
    const choice = new DataView(mem.buffer, ptr, 16);
    const family = groups[kind-6][choice.getUint32(0, true)], key = family.sizes[choice.getUint32(4, true)];
    const value = choice.getFloat64(8, true);
    if (update) {
      update.standard = family.code;
      update.size = key;
      update.length = value;
      return update;
    }
    const sizes = family.sizes.slice(), row = family.rows[key];
    if (kind !== 8) return {sizes, size:key, dimensions:{...row}};
    const [diameter, head, height, drive, depth, pitch] = row;
    const dimensions = {d:diameter, head, h:height, drive, depth};
    if (family.code !== "WoodTX") dimensions.pitch = pitch;
    return {sizes, size:key, lengths:family.lengths[key], length:value, dimensions};
  }
  return {catalogue, select};
}

function readFramePresets(buffer, header) {
  const h = new Uint32Array(buffer, header, 2), d = new DataView(buffer, h[0]);
  const p = new Float64Array(buffer, h[0], h[1]*12), out = {};
  for (let i = 1; i < h[1]; ++i) {
    const j = i*12, k = i*96, mode = d.getUint32(k+32, true);
    const row = {strength:p[j], bands:[p[j+1], p[j+2], p[j+3]]};
    if (mode !== d.getUint32(32, true)) row.mode = mode;
    if (p[j+5] !== p[5]) row.gamma = p[j+5];
    if (d.getUint8(k+36)) row.range = [p[j+6], p[j+7]];
    if (d.getUint8(k+37)) row.feature = [p[j+8], p[j+9], p[j+10], p[j+11]];
    out["tex-" + String(i).padStart(2, "0")] = row;
  }
  return out;
}

function readFrameFieldOptions(buffer, header) {
  const d = new DataView(buffer), bytes = new Uint8Array(buffer), td = new TextDecoder();
  const text = p => td.decode(bytes.subarray(p, bytes.indexOf(0, p)));
  const h = new Uint32Array(buffer, header, 2), rows = new Uint32Array(buffer, h[0], h[1]*4), out = {};
  for (let i = 0; i < rows.length; i += 4) {
    const fields = out[text(rows[i])] ??= {};
    const option = fields[text(rows[i+1])] = {}, spec = rows[i+3], flags = d.getUint16(spec+18, true);
    if (rows[i+2]) option.unit = text(rows[i+2]);
    if (flags & 1) option.minimum = d.getFloat64(spec+24, true);
    if (flags & 2) option.maximum = d.getFloat64(spec+32, true);
    if (flags & 4) option.integer = true;
    if (flags & 16) option.access = "read-write";
  }
  return out;
}

function readFrameGltoImages(bytes,split=false){
  const d=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength);
  if(bytes.byteLength<8||d.getUint32(0,true)!==0x4f544c47)throw Error('Invalid GLTO response');
  const images=new Array(d.getUint32(4,true));
  let o=8;
  for(let i=0;i<images.length;i++){
    if(!bytes[o++]){images[i]=null;continue;}
    const n=d.getUint32(o,true);o+=4;
    images[i]=new Uint8Array(bytes.buffer,bytes.byteOffset+o,n).slice();o+=n;
  }
  // Textures outlive upload. Transfer them separately so they cannot keep
  // the geometry packet alive. Keep its Float64 fields aligned.
  const offset=split?o&7:o;
  return {images,offset,rawBytes:split?bytes.slice(o-offset):bytes};
}

function createFrameMeshPackets(te,td,begin,alloc,free,take){
  function decode(bytes,operation,unpack,extra,options){
    const u8=bytes instanceof Uint8Array?bytes:new Uint8Array(bytes);
    const p=u8.byteLength?alloc(u8):0;
    let aux=0;
    try{
      const n=extra?.byteLength||0;
      if(n)aux=alloc(extra);
      const handle=options===undefined?operation(p,u8.byteLength,aux,n)
        :operation(p,u8.byteLength,aux,n,options.units??1000,options.allowSkeletonOnly?1:0);
      return take(handle,unpack);
    }finally{if(aux)free(aux);if(p)free(p);}
  }

  function reader(bytes,magic,name,view=false,o=4){
    const d=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength);
    if(magic&&(bytes.byteLength<8||d.getUint32(0,true)!==magic))throw Error('Invalid '+name+' response');
    const rU8=()=>bytes[o++],rU32=()=>{const v=d.getUint32(o,true);o+=4;return v;};
    const rI32=()=>{const v=d.getInt32(o,true);o+=4;return v;},rF64=()=>{const v=d.getFloat64(o,true);o+=8;return v;};
    const rStr=()=>{const n=rU32(),s=n?td.decode(bytes.subarray(o,o+n)):'';o+=n;return s;};
    const a4=()=>{o+=(-o)&3;},a8=()=>{o+=(-o)&7;};
    // Only the private, transferred worker packet may back geometry views.
    function array(Type,count,borrow=view){
      if(!count)return new Type();
      const p=bytes.byteOffset+o,n=Type.BYTES_PER_ELEMENT;
      o+=count*n;
      if(p%n)return new Type(new Uint8Array(bytes.buffer,p,count*n).slice().buffer);
      const a=new Type(bytes.buffer,p,count);
      return borrow?a:a.slice();
    }
    return {rU8,rU32,rI32,rF64,rStr,a4,a8,array};
  }

  const api={
    stlRecords(raw,world,first,count){
      const ex=begin(),bytes=count*50,size=128+bytes+2*(count&1);
      if(!Number.isInteger(first)||first<0||!Number.isInteger(count)||count<1||
         3*(first+count)>raw.indices.length||world.length!==16||size>0xffffffff)throw Error('Invalid STL block');
      const p=ex.frame_wasm_alloc(size);
      if(!p)throw Error('Frame WASM OOM');
      try{
        // Store aligned corners at the tail. Each 36-byte triangle is read
        // before its 50-byte record can reach the next triangle.
        const buffer=ex.memory.buffer,xyz=new Float32Array(buffer,p+size-count*36,count*9);
        new Float64Array(buffer,p,16).set(world);
        const {vertices,indices}=raw;
        for(let i=0,j=first*3;i<xyz.length;i+=3){
          const k=indices[j++]*3;
          xyz[i]=vertices[k];xyz[i+1]=vertices[k+1];xyz[i+2]=vertices[k+2];
        }
        if(!ex.frame_wasm_write_stl(p,xyz.byteOffset,count,p+128))throw Error('STL coordinate exceeds Float32 range');
        return new Uint8Array(buffer,p+128,bytes).slice();
      }finally{free(p);}
    },
    unpackSvgo(bytes){
      const {rU8,rU32,rI32,rF64,rStr}=reader(bytes,0x4f475653,'SVGO');
      const oc=rU32(),objects=new Array(oc);
      for(let i=0;i<oc;i++){
        const parentIndex=rI32(),isSpline=rU8()!==0,name=rStr(),matrix=new Float64Array(12);
        for(let k=0;k<12;k++)matrix[k]=rF64();
        let data=null;
        if(isSpline){
          const next=rU32(),angle=Math.max(1,Math.round(rF64()||10)),vc=rU32(),vIds=new Array(vc),vertices={};
          for(let j=0;j<vc;j++){const id=rStr();vIds[j]=id;vertices[id]=[rF64(),rF64(),rF64()];}
          const sc=rU32(),sIds=new Array(sc),segments={};
          for(let j=0;j<sc;j++){const id=rStr(),a=vIds[rU32()],b=vIds[rU32()],ha=[rF64(),rF64(),rF64()],hb=[rF64(),rF64(),rF64()],sequence=rStr();sIds[j]=id;segments[id]={id,a,b,ha,hb,sequence};}
          const qc=rU32(),sequences=new Array(qc);
          for(let j=0;j<qc;j++){const id=rStr(),closed=rU8()!==0,fi=rU32(),sn=rU32(),segs=new Array(sn);for(let k=0;k<sn;k++)segs[k]=sIds[rU32()];sequences[j]={id,segments:segs,closed,first:fi===0xffffffff?null:vIds[fi]};}
          data={version:2,approximation:{angle},next,vertices,segments,sequences,freeHandles:{}};
        }
        objects[i]={parentIndex,isSpline,name,matrix,data};
      }
      return {objects};
    },
    unpack3mfo(bytes,view=false){
      const {rU8,rU32,rI32,rF64,rStr,a4,array}=reader(bytes,0x4f464d33,'3MFO',view);
      const mc=rU32(),materials=new Array(mc);
      for(let i=0;i<mc;i++)materials[i]={name:rStr(),h:rF64(),s:rF64(),l:rF64(),rough:rF64(),metal:rF64(),opac:rF64(),alphaMode:rU8()};
      const msc=rU32(),meshes=new Array(msc);
      for(let i=0;i<msc;i++){
        const vc=rU32(),tc=rU32();a4();
        const vertices=array(Float32Array,vc*3),indices=array(Uint32Array,tc*3);
        const rc=rU32(),ranges=new Array(rc);
        for(let j=0;j<rc;j++){const start=rU32(),count=rU32(),mat=rI32();ranges[j]={start,count,material:mat<0?undefined:mat};}
        meshes[i]={vertices,indices,ranges,nativeExact:true,vertexCount:vc,triangleCount:tc};
      }
      const oc=rU32(),objects=new Array(oc);
      for(let i=0;i<oc;i++){const parentIndex=rI32(),name=rStr(),matrix=new Float64Array(12);for(let k=0;k<12;k++)matrix[k]=rF64();objects[i]={parentIndex,name,matrix,meshIndex:rI32()};}
      return {materials,meshes,objects};
    },
    unpackDxfo(bytes,view=false){
      const {rU8,rU32,rI32,rF64,rStr,a4,a8,array}=reader(bytes,0x4f465844,'DXFO',view);
      const version=rStr()||null,encoding=rStr()||null,hasUnits=rU8()!==0,uVal=rI32(),scale=rF64(),entities=rF64(),expanded=rF64(),curves=rF64(),triangles=rF64(),partial=rU8()!==0;
      const skipped={},sc=rU32();for(let i=0;i<sc;i++)skipped[rStr()]=rF64();
      const features={},fc=rU32();for(let i=0;i<fc;i++)features[rStr()]=rF64();
      const report={format:'DXF',version,encoding,units:hasUnits?uVal:null,scale,entities,expanded,curves,triangles,skipped,features,partial};
      const ic=rU32(),items=new Array(ic);
      for(let i=0;i<ic;i++){
        const name=rStr(),visible=rU8()!==0,isMesh=rU8()!==0;
        if(isMesh){
          const vc=rU32(),tc=rU32();a4();
          const vertices=array(Float32Array,vc*3),indices=array(Uint32Array,tc*3);
          items[i]={name,visible,raw:{vertices,indices,vertexCount:vc,triangleCount:tc,nativeExact:true,ranges:[]}};
        }else{
          const pc=rU32(),paths=new Array(pc);
          for(let j=0;j<pc;j++){
            const closed=rU8()!==0,cc=rU32();a8();
            const f64=array(Float64Array,cc*12,true);
            const cArr=new Array(cc);
            for(let k=0;k<cc;k++){const b=k*12;cArr[k]=[[f64[b],f64[b+1],f64[b+2]],[f64[b+3],f64[b+4],f64[b+5]],[f64[b+6],f64[b+7],f64[b+8]],[f64[b+9],f64[b+10],f64[b+11]]];}
            paths[j]={closed,curves:cArr};
          }
          items[i]={name,visible,paths};
        }
      }
      return {items,report};
    },
    decodeSvg(bytes,fileName='scene.svg'){
      return decode(bytes,begin().frame_wasm_decode_svg,api.unpackSvgo,te.encode(String(fileName??'scene.svg')));
    },
    decode3mf(bytes){return decode(bytes,begin().frame_wasm_decode_3mf,api.unpack3mfo);},
    parseDxf(bytes){return decode(bytes,begin().frame_wasm_parse_dxf,api.unpackDxfo);},
    packGlte(resources){
      const encs=resources.map(r=>{const uri=te.encode(String(r.uri||'')),data=!r.missing&&r.bytes?(r.bytes instanceof Uint8Array?r.bytes:new Uint8Array(r.bytes)):null;return {missing:!!r.missing,uri,data};});
      let total=8;for(const e of encs)total+=1+4+e.uri.byteLength+4+(e.data?e.data.byteLength:0);
      const out=new Uint8Array(total),d=new DataView(out.buffer);
      out[0]=0x47;out[1]=0x4c;out[2]=0x54;out[3]=0x45;d.setUint32(4,encs.length,true);
      let o=8;for(const e of encs){out[o++]=e.missing?1:0;d.setUint32(o,e.uri.byteLength,true);o+=4;out.set(e.uri,o);o+=e.uri.byteLength;const dl=e.data?e.data.byteLength:0;d.setUint32(o,dl,true);o+=4;if(dl){out.set(e.data,o);o+=dl;}}
      return out;
    },
    unpackStpo(bytes,view=false){
      const {rU32,rStr,a4,array}=reader(bytes,0x4f505453,'STPO',view);
      const pc=rU32(),parts=new Array(pc);
      for(let i=0;i<pc;i++){
        const name=rStr(),vc=rU32(),tc=rU32();a4();
        const vertices=array(Float32Array,vc*3),indices=array(Uint32Array,tc*3);
        parts[i]={name,raw:{vertices,indices}};
      }
      return {parts};
    },
    unpackGlto(bytes,split=null){
      const {images,offset}=split||readFrameGltoImages(bytes);
      const {rU8,rU32,rI32,rF64,rStr,a4,a8,array}=reader(bytes,0,null,!!split,offset);
      const rStrVec=()=>{const n=rU32(),a=new Array(n);for(let i=0;i<n;i++)a[i]=rStr();return a;};
      const rF32A=n=>array(Float32Array,n),rU32A=n=>array(Uint32Array,n),rU16A=n=>array(Uint16Array,n),rF64A=n=>array(Float64Array,n);
      const mc=rU32(),materials=new Array(mc);
      for(let i=0;i<mc;i++){
        const name=rStr(),h=rF64(),s=rF64(),l=rF64(),rough=rF64(),metal=rF64(),emm=rF64(),opac=rF64(),bump=rF64(),aoStrength=rF64(),alphaCutoff=rF64(),ior=rF64(),alphaMode=rU8();
        const normalImage=rI32(),aoImage=rI32(),image=rI32(),emissionImage=rI32(),metalRoughImage=rI32(),texcoord=rI32();
        const emissionFactor=rU8()?[rF64(),rF64(),rF64()]:null;
        let transform=undefined;
        if(rU8()){const tf=rU8(),ox=rF64(),oy=rF64(),sx=rF64(),sy=rF64(),rot=rF64(),tc=rI32();transform={};if(tf&1)transform.offset=[ox,oy];if(tf&2)transform.scale=[sx,sy];if(tf&4)transform.rotation=rot;if(tf&8)transform.texCoord=tc;}
        materials[i]={name,h,s,l,rough,metal,emm,opac,bump,opacityChannel:3,roughChannel:1,metalChannel:2,aoChannel:0,aoStrength,alphaMode,alphaCutoff,ior,
          normalImage:normalImage>=0?normalImage:undefined,aoImage:aoImage>=0?aoImage:undefined,image:image>=0?image:undefined,
          emissionImage:emissionImage>=0?emissionImage:undefined,emissionFactor,metalRoughImage:metalRoughImage>=0?metalRoughImage:undefined,texcoord,transform};
      }
      const msc=rU32(),meshes=new Array(msc);
      for(let i=0;i<msc;i++){
        const vc=rU32(),tc=rU32(),hasUV=rU8()!==0,hasSkin=rU8()!==0;a4();
        const vertices=rF32A(vc*3),indices=rU32A(tc*3),uv=hasUV?rF32A(tc*6):null,skinning=hasSkin?{joints:rU16A(vc*4),weights:rF32A(vc*4)}:null;
        const rc=rU32(),ranges=new Array(rc);for(let j=0;j<rc;j++){const start=rU32(),count=rU32(),mat=rI32();ranges[j]={start,count,material:mat>=0?mat:undefined};}
        meshes[i]={vertices,indices,uv,skinning,ranges,nativeExact:true,vertexCount:vc,triangleCount:tc};
      }
      const oc=rU32(),objects=new Array(oc);
      for(let i=0;i<oc;i++){const parentIndex=rI32(),meshIndex=rI32(),name=rStr(),matrix=new Float64Array(12);for(let k=0;k<12;k++)matrix[k]=rF64();objects[i]={parentIndex,meshIndex,name,matrix};}
      let skeletonData=null;
      if(rU8()){
        const units=rF64(),nc=rU32(),nodes=new Array(nc);
        for(let i=0;i<nc;i++){const index=rI32(),parent=rI32(),skin=rI32(),mesh=rI32(),name=rStr(),cc=rU32(),children=new Array(cc);for(let j=0;j<cc;j++)children[j]=rI32();let matrix=null;if(rU8()){matrix=new Float64Array(16);for(let k=0;k<16;k++)matrix[k]=rF64();}const t=[rF64(),rF64(),rF64()],r=[rF64(),rF64(),rF64(),rF64()],s=[rF64(),rF64(),rF64()];nodes[i]={index,name,parent,children,matrix,t,r,s,skin:skin>=0?skin:null,mesh:mesh>=0?mesh:null};}
        const skc=rU32(),skins=new Array(skc);
        for(let i=0;i<skc;i++){const index=rI32(),skeleton=rI32(),name=rStr(),jc=rU32(),joints=new Array(jc);for(let j=0;j<jc;j++)joints[j]=rI32();const ic2=rU32(),inverseBindMatrices=new Array(ic2);for(let j=0;j<ic2;j++){const m=new Float64Array(16);for(let k=0;k<16;k++)m[k]=rF64();inverseBindMatrices[j]=m;}skins[i]={index,name,skeleton:skeleton>=0?skeleton:null,joints,inverseBindMatrices};}
        const ac=rU32(),animations=new Array(ac);
        for(let i=0;i<ac;i++){const index=rI32(),name=rStr(),duration=rF64(),spc=rU32(),samplers=new Array(spc);for(let j=0;j<spc;j++){if(rU8()){const comps=rU32(),interpolation=rStr(),tl=rU32();a8();const times=rF64A(tl),vl=rU32();a8();const values=rF64A(vl);samplers[j]={times,values,comps,interpolation};}else samplers[j]=null;}const chc=rU32(),channels=new Array(chc);for(let j=0;j<chc;j++){const node=rI32(),sampler=rI32(),path=rStr();channels[j]={node,path,sampler};}animations[i]={index,name,duration,channels,samplers};}
        const smc=rU32(),skinnedMeshes=new Array(smc);for(let i=0;i<smc;i++){const nodeIndex=rI32(),meshIndex=rI32(),gltfMeshIndex=rI32(),skinIndex=rI32(),name=rStr();skinnedMeshes[i]={nodeIndex,meshIndex:gltfMeshIndex,skinIndex,name,raw:meshes[meshIndex]};}
        skeletonData={nodes,skins,animations,skinnedMeshes,units};
      }
      const missingBuffers=rStrVec(),missingImages=rStrVec(),skippedImages=rStrVec();
      const spc=rU32(),skippedPrimitives=new Array(spc);for(let i=0;i<spc;i++)skippedPrimitives[i]={mesh:rI32(),primitive:rI32(),reason:rStr()};
      const smsc=rU32(),skippedMeshes=new Array(smsc);for(let i=0;i<smsc;i++)skippedMeshes[i]=rI32();
      const snc=rU32(),skippedNodes=new Array(snc);for(let i=0;i<snc;i++)skippedNodes[i]={node:rI32(),reason:rStr()};
      const unsupportedExtensions=rStrVec(),ignoredFeatures=rStrVec();
      return {objects,meshes,materials,images,skeletonData,importReport:{format:'glTF',missingBuffers,missingImages,skippedImages,skippedPrimitives,skippedMeshes,skippedNodes,unsupportedExtensions,ignoredFeatures}};
    },
    parseStep(bytes){return decode(bytes,begin().frame_wasm_parse_step,api.unpackStpo);},
    decodeGltf(bytes,externalResources=null,options={}){
      return decode(bytes,begin().frame_wasm_decode_gltf,api.unpackGlto,
        externalResources?.length?api.packGlte(externalResources):null,options);
    }
  };
  return api;
}

function readFrameParsedMesh(buffer, header, kind) {
  if (!header) throw Error("Invalid WASM parsed mesh header");
  const h = new Uint32Array(buffer, header, 10), vertexCount = h[0], triangleCount = h[1];
  const out = {
    vertices: new Float32Array(buffer, h[2], vertexCount * 3).slice(),
    indices: new Uint32Array(buffer, h[3], triangleCount * 3).slice(),
    vertexCount, triangleCount, nativeExact: true
  };
  if (kind === "stl") out.backend = "wasm-core";
  if (kind === "obj") {
    out.uv = h[4] && triangleCount ? new Float32Array(buffer, h[4], triangleCount * 6).slice() : null;
    const libraries = new Uint32Array(buffer, h[6], 2 * h[7]), ranges = new Uint32Array(buffer, h[8], 4 * h[9]);
    const decoder = new TextDecoder("utf-8", {ignoreBOM:true});
    const name = (a, i) => decoder.decode(new Uint8Array(buffer, h[5] + a[i], a[i+1]));
    out.mtllibs = new Array(h[7]);
    for (let i = 0; i < h[7]; ++i) out.mtllibs[i] = name(libraries, 2*i);
    out.ranges = new Array(h[9]);
    for (let i = 0; i < h[9]; ++i) {
      const j = i*4;
      out.ranges[i] = {start:ranges[j], count:ranges[j+1], materialName:name(ranges, j+2)};
    }
  }
  return out;
}

function readSplineCellReport(bytes, d, ref, decoder) {
    const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
    const rdI32 = () => { const v = d.getInt32(ref.o, true); ref.o += 4; return v; };
    const rdStr = () => { const n = rd32(); const s = n ? decoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
    const builder = rdStr(), version = rdStr(), algorithm = rdStr(), method = rdStr();
    const parameterization = rdStr(), qualityStage = rdStr();
    const sides = rd32(), loops = rd32(), holes = rd32(), boundary = rd32(), interior = rd32(), triangles = rd32();
    const preservedCollinearSamples = rd32(), boundaryChordSplits = rd32();
    const angleMax = rdI32(), probeBudget = rdI32(), probes = rd32(), fl = bytes[ref.o++];
    if (builder === 'frame-planar') {
        return { builder, algorithm, sides, loops, holes, boundary, interior, triangles, preservedCollinearSamples, boundaryChordSplits };
    }
    const limited = (fl & 2) !== 0;
    const underresolved = (fl & 4) !== 0;
    const qualityGuaranteed = (fl & 8) !== 0;
    return {
        builder, version, algorithm, sides, loops, boundary, interior, triangles,
        angleMax, probeBudget, probes, parameterization,
        boundaryPrecisionLimited: (fl & 1) !== 0,
        limited, underresolved, qualityGuaranteed, qualityStage,
        plan: { algorithm, method, angleMax, probeBudget, limited, underresolved, qualityGuaranteed },
    };
}

function readFrameBooleanResult(buffer, header, sources) {
  const h = new Uint32Array(buffer, header, 16);
  const r = new DataView(buffer, h[13]), offsets = new Uint16Array(buffer, h[14], 69);
  const flag = i => !!r.getUint8(offsets[i]), count = i => r.getUint32(offsets[i], true);
  const code = i => { const x = r.getInt32(offsets[i], true); return x < 0 ? null : x; };
  const number = i => { const x = r.getFloat64(offsets[i], true); return Number.isFinite(x) ? x : 0; };
  const report = {
    backend: flag(0) ? "webgpu-grid-cpu" : "frame-wasm-r6",
    ...(flag(0) && {gpuFilter:{inputTriangles:count(1), candidateTriangles:count(2), readbackBytes:count(3), milliseconds:number(4)}}),
    crossingSeamVertices:count(5), splitFailure:null, topologyValid:flag(6), ambiguous:flag(7),
    grid:count(8), pairClass:code(9), rasterMode:code(10), p32:flag(11),
    uniquePairs:count(12), aabbPairs:count(13), facePairs:count(14), exactPairs:count(15), segmentHits:count(16),
    coplanarPairs:count(17), coplanarSuppressed:count(18), cutFaces:count(19), bandPieces:count(20),
    classifierQueries:count(21), twoSidedPieces:count(22), boundaryA:count(23), boundaryB:count(24),
    nonmanifoldA:count(25), nonmanifoldB:count(26), windingRepairsA:count(27), windingRepairsB:count(28),
    windingConflictsA:count(29), windingConflictsB:count(30), nestAmbA:count(31), nestAmbB:count(32),
    droppedDegenerateA:count(33), droppedDegenerateB:count(34), droppedDuplicateA:count(35),
    droppedDuplicateB:count(36), qualityA:count(37), qualityB:count(38), preflightMs:number(39),
    preparationWorkers:count(40), patchCacheMs:number(41), discoveryMs:number(42), backendMs:number(43),
    compactMs:0, totalMs:number(44), canonicalizeMs:number(45), classifyMs:number(46), splitMs:number(47),
    bandGraphMs:number(48), assemblyMs:number(49), orientationWarnings:count(50), newDefectCount:count(51),
    inheritedDefects:count(52), disjointBounds:flag(53), postprocessMilliseconds:number(54),
    transferTrusted:flag(55), trusted:flag(56), watertight:flag(57), empty:flag(58),
    postTransfer:{vertices:h[1], triangles:h[2]/3, weldedVertices:count(59), tolerance:number(60),
      droppedDegenerate:count(61), droppedDuplicate:count(62), conformedEdges:count(63), boundaryEdges:count(64),
      nonManifoldEdges:count(65), expectsClosed:flag(66), fastPath:flag(67)}
  };
  if (report.trusted && h[2]) report.displayEdgeMilliseconds = number(68);
  if (h[15]) report.localOrigin = Array.from(new Float64Array(buffer, h[15], 3), x => Number.isFinite(x) ? x : 0);
  const copy = (T, p, n) => p && n ? new T(buffer, p, n).slice() : new T(0);
  return {
    rc:h[0]|0, positions:copy(Float32Array, h[6], h[1]*3), indices:copy(Uint32Array, h[7], h[2]),
    faceMaterials:copy(Uint32Array, h[8], h[2]/3),
    ...(sources && {triangleSources:copy(Int32Array, h[9], h[2]/3)}),
    seamPositions:copy(Float32Array, h[10], h[3]*3), seamIndices:copy(Uint32Array, h[11], h[4]),
    displayEdges:copy(Uint32Array, h[12], h[5]), report
  };
}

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
    let hardware;
    const primitives = createFramePrimitives(textEncoder, textDecoder, unpackSpr1, unpackSgo1);
    const {decodeSvg, decode3mf, parseDxf, parseStep, decodeGltf, stlRecords} =
        createFrameMeshPackets(textEncoder, textDecoder, () => ex, allocBytes, p => ex.frame_wasm_free(p), takeBytesHandle);
    const ex = inst.exports;
    const mem = ex.memory;
    wasi.setMemory(mem);

    // Initialize standalone WASM reactor runtime (C++ global constructors) if present.
    if (typeof ex._initialize === 'function') {
        ex._initialize();
    }

    const u8  = () => new Uint8Array(mem.buffer);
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
        const triMatIds    = triMatIdsPtr ? new (flags & 16 ? Uint32Array : Uint16Array)(mem.buffer, triMatIdsPtr, triCount).slice() : null;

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

    function takeBytesHandle(handle, read) {
        if (!handle) throw new Error(lastError());
        try {
            const len = ex.frame_wasm_bytes_len(handle);
            const ptr = ex.frame_wasm_bytes_ptr(handle);
            const bytes = ptr && len ? new Uint8Array(mem.buffer, ptr, len) : new Uint8Array();
            return read ? read(bytes) : bytes.slice();
        } finally {
            ex.frame_wasm_bytes_free(handle);
        }
    }

    // The result must be copied before either the handle or the input storage is released.
    function runBytePacket(operation, bytes) {
        const ptr = allocBytes(bytes);
        try {
            return takeBytesHandle(operation(ptr, bytes.byteLength >>> 0));
        } finally {
            ex.frame_wasm_free(ptr);
        }
    }

    function runClearance(setA, setB, opts, swept) {
        const encSet = (list) => (list || []).map((m) => {
            const idB = textEncoder.encode(String(m?.id ?? ''));
            const occB = textEncoder.encode(String(m?.occurrenceId ?? m?.id ?? ''));
            const pos = m?.positions instanceof Float32Array ? m.positions : Float32Array.from(m?.positions || []);
            const idx = m?.indices instanceof Uint32Array ? m.indices : Uint32Array.from(m?.indices || []);
            const wm = m?.worldMatrix && m.worldMatrix.length === 16 ? m.worldMatrix : [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];
            const vc = Math.floor(pos.length / 3);
            const ic = idx.length;
            return { idB, occB, pos, idx, wm, cs: Number.isFinite(+m?.coordScale) ? +m.coordScale : 1, vc, ic, sz: 8 + idB.byteLength + occB.byteLength + 8 + 128 + 8 + vc * 12 + ic * 4 };
        });
        const aL = encSet(setA), bL = encSet(setB);
        const exIds = (opts.excludedIds || []).map((s) => textEncoder.encode(String(s)));
        const exPairs = (opts.excludedPairs || []).map((s) => textEncoder.encode(String(s)));
        let sz = 4 + 24 + (swept ? 32 : 0) + 16;
        for (const m of aL) sz += m.sz;
        for (const m of bL) sz += m.sz;
        for (const b of exIds) sz += 4 + b.byteLength;
        for (const b of exPairs) sz += 4 + b.byteLength;
        const buf = new Uint8Array(sz);
        const d = new DataView(buf.buffer);
        let o = 0;
        const wS = (b) => { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; };
        const w3 = (v) => { d.setFloat64(o, +v[0] || 0, true); o += 8; d.setFloat64(o, +v[1] || 0, true); o += 8; d.setFloat64(o, +v[2] || 0, true); o += 8; };
        const wSet = (list) => {
            d.setUint32(o, list.length >>> 0, true); o += 4;
            for (const m of list) {
                wS(m.idB); wS(m.occB); d.setFloat64(o, m.cs, true); o += 8;
                for (let k = 0; k < 16; k++) { d.setFloat64(o, +m.wm[k] || 0, true); o += 8; }
                d.setUint32(o, m.vc >>> 0, true); o += 4;
                if (m.vc) { buf.set(new Uint8Array(m.pos.buffer, m.pos.byteOffset, m.vc * 12), o); o += m.vc * 12; }
                d.setUint32(o, m.ic >>> 0, true); o += 4;
                if (m.ic) { buf.set(new Uint8Array(m.idx.buffer, m.idx.byteOffset, m.ic * 4), o); o += m.ic * 4; }
            }
        };
        // CLC1 uses a translation. CLS1 carries a direction and four travel controls.
        buf.set([0x43, 0x4c, swept ? 0x53 : 0x43, 0x31]); o = 4;
        if (swept) {
            w3(opts.direction || [1, 0, 0]);
            d.setFloat64(o, Number.isFinite(+opts.travelMin) ? +opts.travelMin : 0, true); o += 8;
            d.setFloat64(o, Number.isFinite(+opts.travelMax) ? +opts.travelMax : 0, true); o += 8;
            d.setFloat64(o, Number.isFinite(+opts.clearanceMargin) ? +opts.clearanceMargin : 0, true); o += 8;
            d.setFloat64(o, Number.isFinite(+opts.tolerance) ? +opts.tolerance : 1e-4, true); o += 8;
        } else {
            w3(opts.shiftA || [0, 0, 0]);
        }
        wSet(aL); wSet(bL);
        d.setUint32(o, exIds.length >>> 0, true); o += 4; for (const b of exIds) wS(b);
        d.setUint32(o, exPairs.length >>> 0, true); o += 4; for (const b of exPairs) wS(b);
        return runBytePacket(swept ? ex.frame_wasm_clearance_swept : ex.frame_wasm_clearance_closest, buf);
    }

    let cachedCreationCatalog = null;

    const api = {
        exports: ex,
        memory: mem,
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

        uniteKernel() {
            return {
                memory: mem,
                malloc: ex.frame_wasm_alloc,
                free: ex.frame_wasm_free,
                prepare: ex.frame_wasm_unite_prepare,
                prepare_raster: ex.frame_wasm_unite_prepare_raster,
                grid_fits: ex.frame_wasm_unite_admit_v1,
                begin_surface: ex.frame_wasm_unite_begin_surface,
                end_surface: ex.frame_wasm_unite_end_surface,
                surface_counts: ex.frame_wasm_unite_surface_counts,
                perimeter_counts: ex.frame_wasm_unite_perimeter_counts,
                surface_vertices: ex.frame_wasm_unite_surface_vertices,
                surface_indices: ex.frame_wasm_unite_surface_indices,
                resize_surface: ex.frame_wasm_unite_resize_surface,
                finish_surface: ex.frame_wasm_unite_finish_surface,
                contour_slab: ex.frame_wasm_unite_contour_slab,
                begin_volume: ex.frame_wasm_unite_begin_volume,
                end_volume: ex.frame_wasm_unite_end_volume,
                volume_slab: ex.frame_wasm_unite_volume_slab,
                begin_filter: ex.frame_wasm_unite_begin_filter,
                filter_tile: ex.frame_wasm_unite_filter_tile,
                accept_filter_tile: ex.frame_wasm_unite_accept_filter_tile,
                finish_filter: ex.frame_wasm_unite_finish_filter,
                volume_bytes: ex.frame_wasm_unite_volume_bytes,
                contour_volume: ex.frame_wasm_unite_contour_volume,
                refine_contour: ex.frame_wasm_unite_refine_contour,
                volume_ingest_hermite: ex.frame_wasm_unite_volume_ingest_hermite,
                volume_clear_hermite: ex.frame_wasm_unite_volume_clear_hermite,
                volume_hermite_overflow: ex.frame_wasm_unite_volume_hermite_overflow,
                prepare_hermite: ex.frame_wasm_unite_prepare_hermite,
                hermite_qef_data: ex.frame_wasm_unite_hermite_qef_data,
                hermite_qef_meta: ex.frame_wasm_unite_hermite_qef_meta,
                solve_qef_batch: ex.frame_wasm_unite_solve_qef_batch,
                finish_hermite: ex.frame_wasm_unite_finish_hermite,
                volume_begin_restore: ex.frame_wasm_unite_volume_begin_restore,
                volume_restore_base_packed: ex.frame_wasm_unite_volume_restore_base_packed,
                volume_restore_base_len: ex.frame_wasm_unite_volume_restore_base_len,
                volume_restore_smooth_packed: ex.frame_wasm_unite_volume_restore_smooth_packed,
                volume_restore_smooth_len: ex.frame_wasm_unite_volume_restore_smooth_len,
                volume_restore_tile: ex.frame_wasm_unite_volume_restore_tile,
                volume_finish_restore: ex.frame_wasm_unite_volume_finish_restore,
                prepare_relax: ex.frame_wasm_unite_prepare_relax,
                relax_vertex_class: ex.frame_wasm_unite_relax_vertex_class,
                relax_vertex_locks: ex.frame_wasm_unite_relax_vertex_locks,
                relax_packed_field: ex.frame_wasm_unite_relax_packed_field,
                relax_packed_field_len: ex.frame_wasm_unite_relax_packed_field_len,
            };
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

        decodeRGBE(bytes, cameraSample = false) {
            const p = allocBytes(bytes);
            try {
                const raw = takeBytesHandle(ex.frame_wasm_decode_rgbe(p, bytes.byteLength, cameraSample ? 1 : 0));
                const view = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                const width = view.getUint32(0, true), height = view.getUint32(4, true);
                return { width, height, data: new Float32Array(raw.buffer, raw.byteOffset + 8, width * height * 4) };
            } finally {
                ex.frame_wasm_free(p);
            }
        },

        packEnvF16Cdf(rgbaF32, width, height, dome = 0) {
            const p = dome ? 0 : allocBytes(rgbaF32);
            try {
                const raw = takeBytesHandle(ex.frame_wasm_env_pack_f16_cdf(p, width >>> 0, height >>> 0, dome));
                const view = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                const totalWeight = view.getFloat64(0, true);
                const halfBytes = width * height * 8;
                const half = new Uint16Array(raw.buffer, raw.byteOffset + 8, width * height * 4);
                const cdfFloats = (raw.byteLength - 8 - halfBytes) / 4;
                const cdf = new Float32Array(raw.buffer, raw.byteOffset + 8 + halfBytes, cdfFloats).slice();
                return { totalWeight, half, cdf };
            } finally {
                if (p) ex.frame_wasm_free(p);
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

        polygonCreaseCos(angle) { return ex.frame_wasm_poly_crease_cos(angle); },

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
            if (d.op === 'connect') return api.connectMeshes(d.parts);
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
                if (d.op === 'extrudeFaces') {
                    const fArr = Uint32Array.from((d.faces || []).filter(x => Number.isInteger(x) && x >= 0));
                    const hasOff = Array.isArray(d.offset) && d.offset.length === 3 ? 1 : 0;
                    const pOff = hasOff ? allocTemp(Float64Array.from(d.offset)) : 0;
                    return takePolyEdit(ex.frame_wasm_poly_extrude_faces(
                        pPos, vCount, pIdx, idxU32.length >>> 0, pUv, uvF32 ? uvF32.length >>> 0 : 0,
                        fArr.length ? allocTemp(fArr) : 0, fArr.length >>> 0,
                        d.distance ?? 0.25, hasOff, pOff));
                }
                if (d.op === 'extrudeEdges') {
                    const eArr = d.edges?.length ? packEdges(d.edges) : new Uint32Array(0);
                    const pOff = d.offset ? allocTemp(Float64Array.from(d.offset)) : 0;
                    const pFH = ex.frame_wasm_alloc(4);
                    extraAllocs.push(pFH);
                    dv().setUint32(pFH, 0, true);
                    const res = takePolyEdit(ex.frame_wasm_poly_extrude_edges(
                        pPos, vCount, pIdx, idxU32.length >>> 0, pUv, uvF32 ? uvF32.length >>> 0 : 0,
                        eArr.length ? allocTemp(eArr) : 0, (eArr.length >>> 1), pOff, pFH));
                    const fh = dv().getUint32(pFH, true);
                    if (fh) {
                        const rawF = takeBytesHandle(fh);
                        const u = new Uint32Array(rawF.buffer, rawF.byteOffset, rawF.byteLength >>> 2);
                        const fmt = (a, b) => a < b ? a + ':' + b : b + ':' + a;
                        res.frontierEdges = [];
                        for (let i = 0; i + 1 < u.length; i += 2) res.frontierEdges.push(fmt(u[i], u[i + 1]));
                    } else {
                        res.frontierEdges = [];
                    }
                    return res;
                }
                if (d.op === 'duplicateFaces') {
                    const fArr = Uint32Array.from((d.faces || []).filter(x => Number.isInteger(x) && x >= 0));
                    const res = takePolyEdit(ex.frame_wasm_poly_duplicate_faces(
                        pPos, vCount, pIdx, idxU32.length >>> 0, pUv, uvF32 ? uvF32.length >>> 0 : 0,
                        fArr.length ? allocTemp(fArr) : 0, fArr.length >>> 0));
                    const added = Math.max(0, res.triangleCount - triCount);
                    res.newFaces = Array.from({ length: added }, (_, i) => triCount + i);
                    return res;
                }
                if (d.op === 'autoWeld') {
                    const mv = (d.movedVertex ?? d.vertex ?? 0) >>> 0;
                    const tol = d.tolerance ?? -1.0;
                    const h = ex.frame_wasm_poly_auto_weld(
                        pPos, vCount, pIdx, idxU32.length >>> 0, pUv, uvF32 ? uvF32.length >>> 0 : 0,
                        mv, tol);
                    if (!h) throw new Error(lastError());
                    const hp = ex.frame_wasm_poly_edit_header(h);
                    const unchanged = hp ? ((dv().getUint32(hp + 8, true) & 1) !== 0) : false;
                    const res = takePolyEdit(h);
                    res.unchanged = unchanged;
                    res.weldedVertex = res.createdVertex ?? -1;
                    return res;
                }
                if (d.op === 'creaseNormals') {
                    const angle = d.angle ?? (d.creaseCos !== undefined ? Math.acos(Math.max(-1, Math.min(1, d.creaseCos))) * 180 / Math.PI : 44);
                    const raw = takeBytesHandle(ex.frame_wasm_poly_crease_normals(
                        pPos, vCount, pIdx, idxU32.length >>> 0, angle));
                    const v = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                    const ov = v.getUint32(0, true), ot = v.getUint32(4, true);
                    const pOff = raw.byteOffset + 8, nOff = pOff + ov * 12, iOff = nOff + ov * 12;
                    return {
                        vertexCount: ov,
                        triangleCount: ot,
                        positions: new Float32Array(raw.buffer, pOff, ov * 3).slice(),
                        normals: new Float32Array(raw.buffer, nOff, ov * 3).slice(),
                        indices: new Uint32Array(raw.buffer, iOff, ot * 3).slice(),
                        creaseCos: ex.frame_wasm_poly_crease_cos(angle)
                    };
                }
                throw new Error('Unknown polygon operation');
            } finally {
                for (const ptr of extraAllocs) ex.frame_wasm_free(ptr);
                if (pUv) ex.frame_wasm_free(pUv);
                ex.frame_wasm_free(pIdx);
                ex.frame_wasm_free(pPos);
            }
        },

        connectMeshes(parts) {
            if (!Array.isArray(parts) || !parts.length) throw new Error('No meshes to connect');
            const allocs = [];
            const allocTemp = (arr) => { const ptr = allocBytes(arr); allocs.push(ptr); return ptr; };
            const desc = new Uint32Array(parts.length * 14);
            let anyUv = false;
            try {
                for (let i = 0; i < parts.length; ++i) {
                    const p = parts[i], o = i * 14;
                    const pos = p.vertices instanceof Float32Array ? p.vertices : Float32Array.from(p.vertices || []);
                    const idx = p.indices instanceof Uint32Array ? p.indices : Uint32Array.from(p.indices || []);
                    const uv = p.uv ? (p.uv instanceof Float32Array ? p.uv : Float32Array.from(p.uv)) : null;
                    if (uv && uv.length) anyUv = true;
                    const mat = p.matIds ? (p.matIds instanceof Uint32Array ? p.matIds : Uint32Array.from(p.matIds)) : null;
                    const ef = p.edgeFlags ? (p.edgeFlags instanceof Uint8Array ? p.edgeFlags : Uint8Array.from(p.edgeFlags)) : null;
                    const ci = p.cellIds ? (p.cellIds instanceof Uint32Array ? p.cellIds : Uint32Array.from(p.cellIds)) : null;
                    const mx = p.matrix ? (p.matrix instanceof Float64Array ? p.matrix : Float64Array.from(p.matrix)) : null;
                    desc[o + 0] = pos.length ? allocTemp(pos) : 0;
                    desc[o + 1] = (pos.length / 3) >>> 0;
                    desc[o + 2] = idx.length ? allocTemp(idx) : 0;
                    desc[o + 3] = idx.length >>> 0;
                    desc[o + 4] = uv?.length ? allocTemp(uv) : 0;
                    desc[o + 5] = uv ? uv.length >>> 0 : 0;
                    desc[o + 6] = mat?.length ? allocTemp(mat) : 0;
                    desc[o + 7] = mat ? mat.length >>> 0 : 0;
                    desc[o + 8] = (p.baseMaterialId ?? 0xffffffff) >>> 0;
                    desc[o + 9] = ef?.length ? allocTemp(ef) : 0;
                    desc[o + 10] = ef ? ef.length >>> 0 : 0;
                    desc[o + 11] = ci?.length ? allocTemp(ci) : 0;
                    desc[o + 12] = ci ? ci.length >>> 0 : 0;
                    desc[o + 13] = mx?.length === 16 ? allocTemp(mx) : 0;
                }
                const pDesc = allocTemp(desc);
                const pMetaH = ex.frame_wasm_alloc(4);
                allocs.push(pMetaH);
                dv().setUint32(pMetaH, 0, true);
                const h = ex.frame_wasm_poly_connect(pDesc, parts.length >>> 0, pMetaH);
                if (!h) throw new Error(lastError());
                let out;
                try {
                    const hp = ex.frame_wasm_poly_edit_header(h);
                    const view = dv();
                    const vc = view.getUint32(hp + 0, true), tc = view.getUint32(hp + 4, true);
                    const vp = view.getUint32(hp + 16, true), ip = view.getUint32(hp + 20, true);
                    const up = view.getUint32(hp + 24, true), sp = view.getUint32(hp + 28, true);
                    out = {
                        vertices: vp && vc ? new Float32Array(mem.buffer, vp, vc * 3).slice() : new Float32Array(0),
                        indices: ip && tc ? new Uint32Array(mem.buffer, ip, tc * 3).slice() : new Uint32Array(0),
                        uv: anyUv ? (up && tc ? new Float32Array(mem.buffer, up, tc * 6).slice() : new Float32Array(0)) : null,
                        sourceFaces: sp && tc ? new Int32Array(mem.buffer, sp, tc).slice() : new Int32Array(tc),
                        vertexCount: vc,
                        triangleCount: tc,
                        nativeExact: true,
                    };
                } finally {
                    ex.frame_wasm_poly_edit_free(h);
                }
                const mh = dv().getUint32(pMetaH, true);
                if (mh) {
                    const raw = takeBytesHandle(mh);
                    const mv = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                    const fl = mv.getUint32(0, true), palN = mv.getUint32(4, true), tmN = mv.getUint32(8, true), teN = mv.getUint32(12, true), tcN = mv.getUint32(16, true);
                    let off = raw.byteOffset + 20;
                    out.hasAnyUv = (fl & 1) !== 0;
                    out.hasMultiMat = (fl & 2) !== 0;
                    out.hasAnyEdgeFlags = (fl & 4) !== 0;
                    out.hasAnyCellIds = (fl & 8) !== 0;
                    out.materialPalette = palN ? new Uint32Array(raw.buffer, off, palN).slice() : new Uint32Array(0);
                    off += palN * 4;
                    const Ids = fl & 16 ? Uint32Array : Uint16Array;
                    out.triMaterialIds = new Ids(raw.buffer, off, tmN).slice();
                    off += ((out.triMaterialIds.byteLength + 3) & ~3);
                    out.triEdgeFlags = teN ? new Uint8Array(raw.buffer, off, teN).slice() : new Uint8Array(0);
                    off += ((teN + 3) & ~3);
                    out.triCellIds = tcN ? new Uint32Array(raw.buffer, off, tcN).slice() : new Uint32Array(0);
                }
                return out;
            } finally {
                for (const ptr of allocs) ex.frame_wasm_free(ptr);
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

        ...createFrameFastPatch(()=>ex,lastError,takeBytesHandle),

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

        uvStats(uv, triCount, counts = null) { return readFrameUvStats(ex, takeBytesHandle, uv, triCount, counts); },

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
                return readFrameParsedMesh(mem.buffer, ex.frame_wasm_parsed_mesh_header(h), kind);
            } finally {
                if (h) ex.frame_wasm_parsed_mesh_free(h);
                ex.frame_wasm_free(p);
            }
        },

        splineSplit(a, ha, hb, b, t, motion = false, edits, adjacent, occupied) {
            ensureSplineScratch(16 + (edits?.length || 0) / 2);
            const row = new Float64Array(mem.buffer, splineTPtr, 16);
            const put = (i, v) => { row[i] = v[0]; row[i+1] = v[1]; row[i+2] = v[2]; };
            put(0,a); put(3,ha); put(6,hb); put(9,b);
            if (edits) {
                const words = new Uint32Array(mem.buffer, splineTPtr + 128, edits.length);
                words.set(edits);
                if (!ex.frame_wasm_spline_split_edit(splineTPtr, t, +motion, words.length, adjacent, occupied))
                    throw new Error('Invalid spline split');
                for (let i = 0; i < words.length; i++) edits[i] = words[i];
            } else if (!ex.frame_wasm_spline_split(splineTPtr, t, +motion)) throw new Error('Invalid spline split');
            const get = i => [row[i], row[i+1], row[i+2]];
            return [get(0), get(3), get(6), get(9), get(12), row[15]];
        },

        splineCopyPlan(rows) {
            const n = rows.length;
            if (!n || n % 2 || Object.prototype.toString.call(rows) !== '[object Uint32Array]' || rows.byteLength > 0xffffffff)
                throw new Error('Invalid spline copy');
            const large = rows.byteLength > 65536;
            if (!large) {
                ensureSplineScratch(n / 2);
                new Uint32Array(mem.buffer, splineTPtr, n).set(rows);
            }
            const p = large ? allocBytes(rows) : splineTPtr;
            try {
                if (!ex.frame_wasm_spline_copy_plan(p, n / 2)) throw new Error('Invalid spline copy');
                rows.set(new Uint32Array(mem.buffer, p, n));
            } finally {
                if (large) ex.frame_wasm_free(p);
            }
        },

        splineTangentEnds(rows, hard) {
            const n = rows.length;
            if (!n || n % 5 || rows.byteLength > 0xffffffff) throw new Error('Invalid tangent ends');
            const large = rows.byteLength > 65536;
            if (!large) {
                ensureSplineScratch(n);
                f64().set(rows, splineTPtr >>> 3);
            }
            const p = large ? allocBytes(rows) : splineTPtr;
            try {
                if (!ex.frame_wasm_spline_tangent_ends(p, n / 5, +hard)) throw new Error('Invalid tangent ends');
                rows.set(f64().subarray(p >>> 3, (p >>> 3) + n));
            } finally {
                if (large) ex.frame_wasm_free(p);
            }
        },

        splineCarryHandles(rows, count = rows.length / 9) {
            const n = count * 9;
            if (!Number.isInteger(count) || count < 1 || n > rows.length || count > 1024)
                throw new Error('Invalid tangent batch');
            ensureSplineScratch(n);
            const b = splineTPtr >>> 3;
            f64().set(n === rows.length ? rows : rows.subarray(0, n), b);
            if (!ex.frame_wasm_spline_carry_handles(splineTPtr, count)) throw new Error('Invalid tangent data');
            rows.set(f64().subarray(b, b + n));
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

        splinePrimitive(type, params, offset = false) {
            return primitives.splinePrimitive(ex, takeBytesHandle, type, params, offset);
        },

        installSplineFont(bytes) {
            const p = allocBytes(bytes);
            if (!ex.frame_wasm_spline_font_install(p, bytes.byteLength)) {
                ex.frame_wasm_free(p);
                throw new Error('Invalid Frame font data');
            }
        },
        splineFontControlBytes() {
            const h = ex.frame_wasm_spline_font_control_bytes();
            return takeBytesHandle(h);
        },

        hardwareCatalogue() {
            return readFrameHardware(ex, mem).catalogue;
        },

        hardwareSelection(kind, type, size, length, update) {
            return (hardware ??= readFrameHardware(ex, mem)).select(kind, type, size, length, update);
        },

        hardwareAutoName(type, params) {
            return primitives.hardwareAutoName(ex, takeBytesHandle, type, params);
        },

        affineTransform(positions, matrix, doubles = true, destination = null, destinationOffset = 0) {
            const chunk = 98304;
            const pMat = allocBytes(Float64Array.from(matrix));
            const pIn = ex.frame_wasm_alloc(chunk * 4);
            const pOut = ex.frame_wasm_alloc(chunk * (doubles ? 8 : 4));
            if (!pIn || !pOut) {
                if (pOut) ex.frame_wasm_free(pOut);
                if (pIn) ex.frame_wasm_free(pIn);
                ex.frame_wasm_free(pMat);
                throw new Error('WASM OOM');
            }
            const result = destination || (doubles ? new Float64Array(positions.length) : new Float32Array(positions.length));
            try {
                for (let at = 0; at < positions.length; at += chunk) {
                    const count = Math.min(chunk, positions.length - at);
                    new Float32Array(mem.buffer, pIn, count).set(positions.subarray(at, at + count));
                    if (!ex.frame_wasm_affine_transform(pIn, pOut, (count / 3) >>> 0, pMat, doubles ? 1 : 0)) {
                        throw new Error(lastError());
                    }
                    result.set(
                        doubles ? new Float64Array(mem.buffer, pOut, count) : new Float32Array(mem.buffer, pOut, count),
                        destinationOffset + at
                    );
                }
            } finally {
                ex.frame_wasm_free(pOut);
                ex.frame_wasm_free(pIn);
                ex.frame_wasm_free(pMat);
            }
            return result;
        },

        paramSolidCage(type, params, offset = false, resolve = false) {
            return primitives.paramSolidCage(ex, takeBytesHandle, type, params, offset, resolve);
        },

        resolveCage(data, previous = null) {
            const cgr = packCgr1(data, previous);
            const bytes = runBytePacket(ex.frame_wasm_cage_resolve, cgr);
            return unpackCgo1(bytes, data, previous);
        },

        translatedRingCells(data) {
            if (!ex.frame_wasm_cage_ring_candidate(data?.sequences?.length || 0)) return null;
            const cgr = packCgr1(data, null);
            const bytes = runBytePacket(ex.frame_wasm_cage_translated_rings, cgr);
            if (bytes.byteLength === 4 && bytes[0] === 0x43 && bytes[1] === 0x47 && bytes[2] === 0x4e && bytes[3] === 0x30) {
                return null;
            }
            return unpackCgo1(bytes, data, null);
        },

        cubicFit(p0, p3, tanA, tanB, samples, options = {}) {
            const buf = packCft1(p0, p3, tanA, tanB, samples, options);
            const bytes = runBytePacket(ex.frame_wasm_cubic_fit, buf);
            return unpackCfo1(bytes);
        },

        outlinePrepare(paths, options = {}) {
            const fitTol = options?.fitTolerance ?? -1;
            const buf = packOlp1(paths, fitTol);
            const bytes = runBytePacket(ex.frame_wasm_outline_prepare, buf);
            return unpackOlo1(bytes, paths, fitTol);
        },

        outlineFree(handleOrPrepared) {
            const h = typeof handleOrPrepared === 'number' ? handleOrPrepared : (handleOrPrepared?._handle || 0);
            return h ? ex.frame_wasm_outline_free(h >>> 0) !== 0 : false;
        },

        outlineOffset(prepared, distance, options = {}) {
            const miter = typeof options === 'number' ? options : (options?.miterLimit ?? 4);
            const run = (h) => {
                const resH = ex.frame_wasm_outline_offset(h >>> 0, Number(distance), Number(miter));
                if (!resH) {
                    const msg = lastError();
                    const e = new Error(msg);
                    e.code = msg;
                    throw e;
                }
                return takeBytesHandle(resH);
            };
            let bytes;
            try {
                bytes = run(prepared._handle);
            } catch (e) {
                if (e.code === 'OUTLINE_HANDLE_EVICTED' && prepared._paths) {
                    const re = api.outlinePrepare(prepared._paths, { fitTolerance: prepared._fitTol });
                    prepared._handle = re._handle;
                    bytes = run(prepared._handle);
                } else {
                    throw e;
                }
            }
            return unpackOlr1(bytes);
        },

        outlineArrangement(paths, rule = 'positive', stats = null) {
            const buf = packOla1(paths, rule);
            const bytes = runBytePacket(ex.frame_wasm_outline_arrangement, buf);
            return unpackOlp2(bytes, stats);
        },

        generateSplineCage(type, inputs, params = {}, axis = null, direct = false, mode = 0) {
            const buf = packSgi1(type, inputs, params, axis, direct, mode);
            const bytes = runBytePacket(ex.frame_wasm_spline_generate, buf);
            if (bytes.byteLength === 4 && bytes[0] === 0x53 && bytes[1] === 0x47 && bytes[2] === 0x4e && bytes[3] === 0x30) {
                return null;
            }
            return unpackSgo1(bytes);
        },

        planarExtrusion(profile, params = {}) {
            const res = api.generateSplineCage('extrude', [profile], params, null, true, 1);
            if (!res) return null;
            return { data: res.data, profileToken: res.profileToken, surface: res.surface };
        },

        orderedExtrusion(profile, params = {}) {
            const res = api.generateSplineCage('extrude', [profile], params, null, true, 2);
            if (!res) return null;
            return { delta: res.delta, parameters: res.parameters, profileToken: res.profileToken, surface: res.surface };
        },

        reusePlanarExtrusion(token, params = {}) {
            if (!token || ((params['start cap'] !== false && +params['start fillet']) || (params['end cap'] !== false && +params['end fillet']))) return null;
            const offset = +params.offset || 0;
            if (Math.abs(offset) <= 1e-9) return null;
            const h = ex.frame_wasm_extrusion_reuse(token >>> 0, offset, params['start cap'] !== false ? 1 : 0, params['end cap'] !== false ? 1 : 0);
            const bytes = takeBytesHandle(h);
            if (bytes.byteLength === 4 && bytes[0] === 0x53 && bytes[1] === 0x47 && bytes[2] === 0x4e && bytes[3] === 0x30) return null;
            const res = unpackSgo1(bytes);
            return { delta: res.delta, surface: res.surface };
        },

        extrusionPlanFree(token) {
            return token ? ex.frame_wasm_extrusion_plan_free(token >>> 0) !== 0 : false;
        },

        booleanPrepareOperand(parts) {
            const list = Array.isArray(parts) ? parts : [parts];
            const allocs = [];
            const descBuf = new ArrayBuffer(Math.max(1, list.length) * 28);
            const dvDesc = new DataView(descBuf);
            try {
                for (let i = 0; i < list.length; i++) {
                    const p = list[i];
                    const pos = p.positions instanceof Float32Array ? p.positions : Float32Array.from(p.positions || []);
                    const idx = p.indices instanceof Uint32Array ? p.indices : Uint32Array.from(p.indices || []);
                    const mat = p.faceMaterials ? (p.faceMaterials instanceof Uint32Array ? p.faceMaterials : Uint32Array.from(p.faceMaterials)) : null;
                    const mx = p.matrix ? (p.matrix instanceof Float64Array ? p.matrix : Float64Array.from(p.matrix)) : null;
                    const pPos = pos.length ? allocBytes(pos) : 0; if (pPos) allocs.push(pPos);
                    const pIdx = idx.length ? allocBytes(idx) : 0; if (pIdx) allocs.push(pIdx);
                    const pMat = mat && mat.length ? allocBytes(mat) : 0; if (pMat) allocs.push(pMat);
                    const pMx = mx && mx.length === 16 ? allocBytes(mx) : 0; if (pMx) allocs.push(pMx);
                    const o = i * 28;
                    dvDesc.setUint32(o + 0, pPos, true);
                    dvDesc.setUint32(o + 4, (pos.length / 3) >>> 0, true);
                    dvDesc.setUint32(o + 8, pIdx, true);
                    dvDesc.setUint32(o + 12, idx.length >>> 0, true);
                    dvDesc.setUint32(o + 16, pMat, true);
                    dvDesc.setUint32(o + 20, pMx, true);
                    dvDesc.setUint32(o + 24, pMx ? 1 : 0, true);
                }
                const pDesc = list.length ? allocBytes(new Uint8Array(descBuf)) : 0;
                if (pDesc) allocs.push(pDesc);
                const h = ex.frame_wasm_boolean_prepare_operand(pDesc, list.length >>> 0);
                return h ? takeBytesHandle(h) : null;
            } finally {
                for (let i = allocs.length - 1; i >= 0; i--) ex.frame_wasm_free(allocs[i]);
            }
        },

        booleanRun(op, partsA, partsB, opts = {}) {
            const listA = Array.isArray(partsA) ? partsA : [partsA];
            const listB = Array.isArray(partsB) ? partsB : [partsB];
            const allocs = [];
            const packParts = (list) => {
                if (!list.length) return 0;
                const buf = new ArrayBuffer(list.length * 28);
                const d = new DataView(buf);
                for (let i = 0; i < list.length; i++) {
                    const p = list[i];
                    const pos = p.positions instanceof Float32Array ? p.positions : Float32Array.from(p.positions || []);
                    const idx = p.indices instanceof Uint32Array ? p.indices : Uint32Array.from(p.indices || []);
                    const mat = p.faceMaterials ? (p.faceMaterials instanceof Uint32Array ? p.faceMaterials : Uint32Array.from(p.faceMaterials)) : null;
                    const mx = p.matrix ? (p.matrix instanceof Float64Array ? p.matrix : Float64Array.from(p.matrix)) : null;
                    const pPos = pos.length ? allocBytes(pos) : 0; if (pPos) allocs.push(pPos);
                    const pIdx = idx.length ? allocBytes(idx) : 0; if (pIdx) allocs.push(pIdx);
                    const pMat = mat && mat.length ? allocBytes(mat) : 0; if (pMat) allocs.push(pMat);
                    const pMx = mx && mx.length === 16 ? allocBytes(mx) : 0; if (pMx) allocs.push(pMx);
                    const o = i * 28;
                    d.setUint32(o + 0, pPos, true);
                    d.setUint32(o + 4, (pos.length / 3) >>> 0, true);
                    d.setUint32(o + 8, pIdx, true);
                    d.setUint32(o + 12, idx.length >>> 0, true);
                    d.setUint32(o + 16, pMat, true);
                    d.setUint32(o + 20, pMx, true);
                    d.setUint32(o + 24, pMx ? 1 : 0, true);
                }
                const ptr = allocBytes(new Uint8Array(buf));
                allocs.push(ptr);
                return ptr;
            };
            let sess = 0, resH = 0;
            try {
                const pA = packParts(listA);
                const pB = packParts(listB);
                const preA = opts.prepreparedA || null;
                const preB = opts.prepreparedB || null;
                const pPreA = preA && preA.byteLength ? allocBytes(preA) : 0; if (pPreA) allocs.push(pPreA);
                const pPreB = preB && preB.byteLength ? allocBytes(preB) : 0; if (pPreB) allocs.push(pPreB);
                const wantFilter = typeof opts.filter === 'function' ? 1 : 0;
                sess = ex.frame_wasm_boolean_begin(
                    op >>> 0, pA, listA.length >>> 0, pB, listB.length >>> 0,
                    pPreA, preA ? preA.byteLength >>> 0 : 0,
                    pPreB, preB ? preB.byteLength >>> 0 : 0,
                    opts.remotePreparedUsed ? 1 : 0, wantFilter
                );
                if (!sess) throw new Error(lastError());
                let masks = null, filterMs = 0;
                if (wantFilter) {
                    const shp = ex.frame_wasm_boolean_session_header(sess);
                    const sd = dv();
                    if (sd.getUint32(shp, true) !== 0) {
                        const bap = sd.getUint32(shp + 4, true), bal = sd.getUint32(shp + 8, true);
                        const bbp = sd.getUint32(shp + 12, true), bbl = sd.getUint32(shp + 16, true);
                        const boxesA = bap && bal ? new Uint32Array(mem.buffer, bap, bal).slice() : new Uint32Array(0);
                        const boxesB = bbp && bbl ? new Uint32Array(mem.buffer, bbp, bbl).slice() : new Uint32Array(0);
                        const t0 = performance.now();
                        masks = opts.filter([boxesA, boxesB]);
                        filterMs = performance.now() - t0;
                    }
                }
                const mA = masks && masks[0] ? masks[0] : null;
                const mB = masks && masks[1] ? masks[1] : null;
                const pMA = mA && mA.length ? allocBytes(mA) : 0; if (pMA) allocs.push(pMA);
                const pMB = mB && mB.length ? allocBytes(mB) : 0; if (pMB) allocs.push(pMB);
                const cp = opts.cagePoints ? (opts.cagePoints instanceof Float32Array ? opts.cagePoints : Float32Array.from(opts.cagePoints)) : null;
                const cl = opts.cageLines ? (opts.cageLines instanceof Uint32Array ? opts.cageLines : Uint32Array.from(opts.cageLines)) : null;
                const pCP = cp && cp.length ? allocBytes(cp) : 0; if (pCP) allocs.push(pCP);
                const pCL = cl && cl.length ? allocBytes(cl) : 0; if (pCL) allocs.push(pCL);
                const sToFinish = sess;
                sess = 0; // finish always consumes session
                resH = ex.frame_wasm_boolean_finish(
                    sToFinish,
                    pMA, mA ? mA.length >>> 0 : 0,
                    pMB, mB ? mB.length >>> 0 : 0,
                    mA && mB ? (mA.byteLength + mB.byteLength) >>> 0 : 0,
                    filterMs,
                    pCP, cp ? cp.length >>> 0 : 0,
                    pCL, cl ? cl.length >>> 0 : 0
                );
                if (!resH) throw new Error(lastError());
                return readFrameBooleanResult(mem.buffer, ex.frame_wasm_boolean_result_header(resH), true);
            } finally {
                if (resH) ex.frame_wasm_boolean_result_free(resH);
                if (sess) ex.frame_wasm_boolean_session_free(sess);
                for (let i = allocs.length - 1; i >= 0; i--) ex.frame_wasm_free(allocs[i]);
            }
        },

        booleanPlanar(contoursA, contoursB, op, curveSource = null) {
            const cA = contoursA || [], cB = contoursB || [];
            let size = 16;
            for (const loops of [cA, cB]) for (const l of loops) size += 4 + l.length * 16;
            if (curveSource) {
                size += 4 + (curveSource.curves?.length || 0) * (64 + 12 + 8);
                for (let side = 0; side < 2; side++) {
                    const loops = curveSource.edges?.[side] || [];
                    size += 4;
                    for (const l of loops) size += 4 + l.length * 20;
                }
            }
            const buf = new ArrayBuffer(size);
            const d = new DataView(buf);
            let o = 0;
            d.setUint32(o, op >>> 0, true); o += 4;
            d.setUint32(o, curveSource ? 1 : 0, true); o += 4;
            d.setUint32(o, cA.length >>> 0, true); o += 4;
            d.setUint32(o, cB.length >>> 0, true); o += 4;
            for (const loops of [cA, cB]) {
                for (const l of loops) {
                    d.setUint32(o, l.length >>> 0, true); o += 4;
                    for (const p of l) {
                        d.setFloat64(o, p[0], true); o += 8;
                        d.setFloat64(o, p[1], true); o += 8;
                    }
                }
            }
            if (curveSource) {
                const cs = curveSource.curves || [];
                d.setUint32(o, cs.length >>> 0, true); o += 4;
                for (let i = 0; i < cs.length; i++) {
                    const c = cs[i];
                    for (let k = 0; k < 4; k++) {
                        d.setFloat64(o, c.cp[k][0], true); o += 8;
                        d.setFloat64(o, c.cp[k][1], true); o += 8;
                    }
                    d.setUint32(o, (c.path ?? i) >>> 0, true); o += 4;
                    d.setUint32(o, (c.piece ?? 0) >>> 0, true); o += 4;
                    d.setUint32(o, c.soft ? 1 : 0, true); o += 4;
                    d.setFloat64(o, c.angle ?? 10, true); o += 8;
                }
                for (let side = 0; side < 2; side++) {
                    const loops = curveSource.edges?.[side] || [];
                    d.setUint32(o, loops.length >>> 0, true); o += 4;
                    for (const l of loops) {
                        d.setUint32(o, l.length >>> 0, true); o += 4;
                        for (const sp of l) {
                            d.setUint32(o, sp.curve >>> 0, true); o += 4;
                            d.setFloat64(o, sp.t0, true); o += 8;
                            d.setFloat64(o, sp.t1, true); o += 8;
                        }
                    }
                }
            }
            const pIn = allocBytes(new Uint8Array(buf));
            let raw;
            try {
                raw = takeBytesHandle(ex.frame_wasm_boolean_planar(pIn, buf.byteLength >>> 0));
            } finally {
                ex.frame_wasm_free(pIn);
            }
            const rv = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
            let ro = 0;
            const outContoursCount = rv.getUint32(ro, true); ro += 4;
            const outHasCurves = rv.getUint32(ro, true) !== 0; ro += 4;
            const outCurveContoursCount = rv.getUint32(ro, true); ro += 4;
            const coincidentPairs = rv.getUint32(ro, true); ro += 4;
            const addedSamples = rv.getUint32(ro, true); ro += 4;
            const inputEdges = rv.getUint32(ro, true); ro += 4;
            const pairTests = rv.getUint32(ro, true); ro += 4;
            const intersections = rv.getUint32(ro, true); ro += 4;
            const testedSegments = rv.getUint32(ro, true); ro += 4;
            const outputEdges = rv.getUint32(ro, true); ro += 4;
            const outputContours = rv.getUint32(ro, true); ro += 4;
            const editableSegments = rv.getUint32(ro, true); ro += 4;
            const refinedJunctions = rv.getUint32(ro, true); ro += 4;
            ro += 4; // align 8
            const alignMs = rv.getFloat64(ro, true); ro += 8;
            const tolerance = rv.getFloat64(ro, true); ro += 8;
            const wallMs = rv.getFloat64(ro, true); ro += 8;
            const maxJunctionResidual = rv.getFloat64(ro, true); ro += 8;
            const contours = [];
            for (let i = 0; i < outContoursCount; i++) {
                const len = rv.getUint32(ro, true); ro += 4;
                const loop = new Array(len);
                for (let j = 0; j < len; j++) {
                    const x = rv.getFloat64(ro, true); ro += 8;
                    const y = rv.getFloat64(ro, true); ro += 8;
                    loop[j] = [x, y];
                }
                contours.push(loop);
            }
            const out = {
                contours,
                report: {
                    backend: 'planar-boundary-r6',
                    planar: true,
                    empty: !contours.length,
                    trusted: true,
                    curveAlignment: outHasCurves ? { coincidentPairs, addedSamples, milliseconds: alignMs } : null,
                    inputEdges, pairTests, intersections, testedSegments, outputEdges, outputContours,
                    tolerance, wallMilliseconds: wallMs,
                },
            };
            if (outHasCurves) {
                const curveContours = [];
                for (let i = 0; i < outCurveContoursCount; i++) {
                    const len = rv.getUint32(ro, true); ro += 4;
                    const loop = new Array(len);
                    for (let j = 0; j < len; j++) {
                        const cp = new Array(4);
                        for (let k = 0; k < 4; k++) {
                            const x = rv.getFloat64(ro, true); ro += 8;
                            const y = rv.getFloat64(ro, true); ro += 8;
                            cp[k] = [x, y];
                        }
                        const curve = rv.getUint32(ro, true); ro += 4;
                        const soft = rv.getUint32(ro, true) !== 0; ro += 4;
                        const t0 = rv.getFloat64(ro, true); ro += 8;
                        const t1 = rv.getFloat64(ro, true); ro += 8;
                        const angle = rv.getFloat64(ro, true); ro += 8;
                        loop[j] = { cp, curve, t0, t1, angle, soft };
                    }
                    curveContours.push(loop);
                }
                out.curveContours = curveContours;
                out.curveReport = {
                    method: 'source-cubic-spans',
                    editableSegments, refinedJunctions, maxJunctionResidual,
                };
            }
            return out;
        },

        booleanFloatCheck(positions, indices, expectsClosed = true) {
            const p = positions instanceof Float32Array ? positions : Float32Array.from(positions);
            const ix = indices instanceof Uint32Array ? indices : Uint32Array.from(indices);
            const pPos = p.length ? allocBytes(p) : 0;
            const pIdx = ix.length ? allocBytes(ix) : 0;
            try {
                const raw = takeBytesHandle(ex.frame_wasm_boolean_float_check(pPos, p.length >>> 0, pIdx, ix.length >>> 0, expectsClosed ? 1 : 0));
                const v = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                if (!v.getUint32(0, true)) return null;
                const repLen = v.getUint32(20, true);
                const repeatCorners = repLen ? new Uint32Array(raw.buffer, raw.byteOffset + 24, repLen).slice() : new Uint32Array(0);
                return {
                    boundaryEdges: v.getUint32(4, true),
                    nonManifoldEdges: v.getUint32(8, true),
                    fastPath: v.getUint32(12, true) !== 0,
                    topologyValid: v.getUint32(16, true) !== 0,
                    repeatCorners,
                };
            } finally {
                if (pIdx) ex.frame_wasm_free(pIdx);
                if (pPos) ex.frame_wasm_free(pPos);
            }
        },

        booleanDisplayEdges(positions, indices, cagePoints = null, cageLines = null, seamPositions = null, seamIndices = null, repeatCorners = null) {
            const p = positions instanceof Float32Array ? positions : Float32Array.from(positions || []);
            const ix = indices instanceof Uint32Array ? indices : Uint32Array.from(indices || []);
            const cp = cagePoints ? (cagePoints instanceof Float32Array ? cagePoints : Float32Array.from(cagePoints)) : new Float32Array(0);
            const cl = cageLines ? (cageLines instanceof Uint32Array ? cageLines : Uint32Array.from(cageLines)) : new Uint32Array(0);
            const sp = seamPositions ? (seamPositions instanceof Float32Array ? seamPositions : Float32Array.from(seamPositions)) : new Float32Array(0);
            const si = seamIndices ? (seamIndices instanceof Uint32Array ? seamIndices : Uint32Array.from(seamIndices)) : new Uint32Array(0);
            const rc = repeatCorners ? (repeatCorners instanceof Uint32Array ? repeatCorners : Uint32Array.from(repeatCorners)) : new Uint32Array(0);
            const allocs = [];
            const a = (arr) => { const ptr = arr.length ? allocBytes(arr) : 0; if (ptr) allocs.push(ptr); return ptr; };
            try {
                const raw = takeBytesHandle(ex.frame_wasm_boolean_display_edges(
                    a(p), p.length >>> 0, a(ix), ix.length >>> 0,
                    a(cp), cp.length >>> 0, a(cl), cl.length >>> 0,
                    a(sp), sp.length >>> 0, a(si), si.length >>> 0,
                    a(rc), rc.length >>> 0
                ));
                return raw.byteLength ? new Uint32Array(raw.buffer, raw.byteOffset, raw.byteLength >>> 2).slice() : new Uint32Array(0);
            } finally {
                for (let i = allocs.length - 1; i >= 0; i--) ex.frame_wasm_free(allocs[i]);
            }
        },

        booleanTriangulatePslg(points, outer, segs) {
            const xy = new Float64Array(points.length * 2);
            for (let i = 0; i < points.length; i++) {
                xy[i * 2] = Array.isArray(points[i]) ? points[i][0] : points[i].x;
                xy[i * 2 + 1] = Array.isArray(points[i]) ? points[i][1] : points[i].y;
            }
            const oArr = Uint32Array.from(outer);
            const sArr = new Uint32Array(segs.length * 2);
            for (let i = 0; i < segs.length; i++) { sArr[i * 2] = segs[i][0]; sArr[i * 2 + 1] = segs[i][1]; }
            const pXY = xy.length ? allocBytes(xy) : 0;
            const pO = oArr.length ? allocBytes(oArr) : 0;
            const pS = sArr.length ? allocBytes(sArr) : 0;
            try {
                const raw = takeBytesHandle(ex.frame_wasm_boolean_triangulate_pslg(pXY, points.length >>> 0, pO, oArr.length >>> 0, pS, segs.length >>> 0));
                const v = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                const ok = v.getUint32(0, true) !== 0;
                const tc = v.getUint32(4, true);
                const tris = [];
                for (let i = 0; i < tc; i++) {
                    const base = 8 + i * 12;
                    tris.push([v.getUint32(base, true), v.getUint32(base + 4, true), v.getUint32(base + 8, true)]);
                }
                return { ok, tris };
            } finally {
                if (pS) ex.frame_wasm_free(pS);
                if (pO) ex.frame_wasm_free(pO);
                if (pXY) ex.frame_wasm_free(pXY);
            }
        },

        booleanRayVoteBatch(posF64, triV, rays) {
            const p = posF64 instanceof Float64Array ? posF64 : Float64Array.from(posF64);
            const ix = triV instanceof Uint32Array ? triV : Uint32Array.from(triV);
            const r = new Float64Array(rays.length * 6);
            for (let i = 0; i < rays.length; i++) r.set(rays[i], i * 6);
            const pP = p.length ? allocBytes(p) : 0;
            const pI = ix.length ? allocBytes(ix) : 0;
            const pR = r.length ? allocBytes(r) : 0;
            try {
                const raw = takeBytesHandle(ex.frame_wasm_boolean_ray_vote_batch(pP, (p.length / 3) >>> 0, pI, ix.length >>> 0, pR, rays.length >>> 0));
                const v = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                const nodeCount = v.getUint32(0, true);
                const triCount = v.getUint32(4, true);
                const rayCount = v.getUint32(8, true);
                const leafCount = v.getUint32(12, true);
                const votes = new Int32Array(raw.buffer, raw.byteOffset + 16, rayCount).slice();
                const leaves = [];
                let lo = 16 + rayCount * 4;
                for (let i = 0; i < leafCount; i++) {
                    leaves.push({ start: v.getUint32(lo, true), end: v.getUint32(lo + 4, true) });
                    lo += 8;
                }
                return { nodeCount, triCount, votes, leaves };
            } finally {
                if (pR) ex.frame_wasm_free(pR);
                if (pI) ex.frame_wasm_free(pI);
                if (pP) ex.frame_wasm_free(pP);
            }
        },

        booleanRayLeavesCheck(posF64, triV, rays) {
            const p = posF64 instanceof Float64Array ? posF64 : Float64Array.from(posF64);
            const ix = triV instanceof Uint32Array ? triV : Uint32Array.from(triV);
            const r = new Float64Array(rays.length * 6);
            for (let i = 0; i < rays.length; i++) r.set(rays[i], i * 6);
            const pP = p.length ? allocBytes(p) : 0;
            const pI = ix.length ? allocBytes(ix) : 0;
            const pR = r.length ? allocBytes(r) : 0;
            try {
                const raw = takeBytesHandle(ex.frame_wasm_boolean_ray_leaves_check(pP, (p.length / 3) >>> 0, pI, ix.length >>> 0, pR, rays.length >>> 0));
                const v = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                let o = 0;
                const initialNodes = v.getUint32(o, true); o += 4;
                const rayCount = v.getUint32(o, true); o += 4;
                const results = [];
                for (let i = 0; i < rayCount; i++) {
                    const afterNodes = v.getUint32(o, true); o += 4;
                    const leafCount = v.getUint32(o, true); o += 4;
                    const leaves = [];
                    for (let j = 0; j < leafCount; j++) {
                        leaves.push({ start: v.getUint32(o, true), end: v.getUint32(o + 4, true) });
                        o += 8;
                    }
                    results.push({ afterNodes, leaves });
                }
                return { initialNodes, results };
            } finally {
                if (pR) ex.frame_wasm_free(pR);
                if (pI) ex.frame_wasm_free(pI);
                if (pP) ex.frame_wasm_free(pP);
            }
        },

        booleanTopoCheck(positions, indices, offset = 0, queries = []) {
            const p = positions instanceof Float32Array ? positions : Float32Array.from(positions);
            const ix = indices instanceof Uint32Array ? indices : Uint32Array.from(indices);
            const q = new Uint32Array(queries.length * 3);
            for (let i = 0; i < queries.length; i++) { q[i * 3] = queries[i][0]; q[i * 3 + 1] = queries[i][1]; q[i * 3 + 2] = queries[i][2]; }
            const pP = p.length ? allocBytes(p) : 0;
            const pI = ix.length ? allocBytes(ix) : 0;
            const pQ = q.length ? allocBytes(q) : 0;
            try {
                const raw = takeBytesHandle(ex.frame_wasm_boolean_topo_check(pP, (p.length / 3) >>> 0, pI, ix.length >>> 0, offset >>> 0, pQ, queries.length >>> 0));
                const v = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                let o = 0;
                const faceCount = v.getUint32(o, true); o += 4;
                const edgeCount = v.getUint32(o, true); o += 4;
                const windingRepairs = v.getUint32(o, true); o += 4;
                const nonManifoldEdges = v.getUint32(o, true); o += 4;
                const triVLen = v.getUint32(o, true); o += 4;
                const adjLen = v.getUint32(o, true); o += 4;
                const qCount = v.getUint32(o, true); o += 4;
                const triV = triVLen ? new Uint32Array(raw.buffer, raw.byteOffset + o, triVLen).slice() : new Uint32Array(0); o += triVLen * 4;
                const triE = triVLen ? new Uint32Array(raw.buffer, raw.byteOffset + o, triVLen).slice() : new Uint32Array(0); o += triVLen * 4;
                const adj = adjLen ? new Int32Array(raw.buffer, raw.byteOffset + o, adjLen).slice() : new Int32Array(0); o += adjLen * 4;
                const answers = qCount ? new Int32Array(raw.buffer, raw.byteOffset + o, qCount).slice() : new Int32Array(0);
                return { faceCount, edgeCount, stats: { windingRepairs, nonManifoldEdges }, triV, triE, adj, answers };
            } finally {
                if (pQ) ex.frame_wasm_free(pQ);
                if (pI) ex.frame_wasm_free(pI);
                if (pP) ex.frame_wasm_free(pP);
            }
        },

        normalMapPresets() {
            return readFramePresets(mem.buffer, ex.frame_wasm_normal_map_presets_v1());
        },

        generateNormalMap(rgba, width, height, strength = 1.0, pathHint = '') {
            const src = rgba instanceof Uint8Array ? rgba : new Uint8Array(rgba.buffer, rgba.byteOffset, rgba.byteLength);
            const pathBytes = pathHint ? textEncoder.encode(String(pathHint)) : null;
            const pImg = allocBytes(src);
            const pPath = pathBytes && pathBytes.byteLength ? allocBytes(pathBytes) : 0;
            try {
                const h = ex.frame_wasm_normal_map_generate(pImg, width >>> 0, height >>> 0, Number(strength), pPath, pathBytes ? pathBytes.byteLength : 0);
                return takeBytesHandle(h);
            } finally {
                if (pPath) ex.frame_wasm_free(pPath);
                ex.frame_wasm_free(pImg);
            }
        },

        splineLineCut(data, options = {}) {
            const buf = packSlc1(data, options);
            const bytes = runBytePacket(ex.frame_wasm_spline_line_cut, buf);
            return unpackSlco(bytes, data);
        },

        splineBevel(args = {}) {
            const buf = packSbv1(args);
            const bytes = runBytePacket(ex.frame_wasm_spline_bevel, buf);
            return unpackSbvo(bytes);
        },

        splineOutlineAnalyze(data, segmentIds, options = {}) {
            const buf = packSoa1(data, segmentIds, options);
            const bytes = runBytePacket(ex.frame_wasm_spline_outline_analyze, buf);
            return unpackSoao(bytes);
        },

        splineOutlinePrepare(data, segmentIds, options = {}, flexible = true) {
            const buf = packSop1(data, segmentIds, options, flexible);
            const bytes = runBytePacket(ex.frame_wasm_spline_outline_prepare, buf);
            return unpackSopo(bytes, data, segmentIds, options, flexible);
        },

        splineOutlineFree(handleOrPrepared) {
            const h = typeof handleOrPrepared === 'number' ? handleOrPrepared : (handleOrPrepared?._handle || 0);
            return h ? ex.frame_wasm_spline_outline_free(h >>> 0) !== 0 : false;
        },

        splineOutlineApply(data, segmentIds, options = {}) {
            const prepared = options?.prepared || null;
            const buf = packSox1(data, segmentIds, options);
            const pIn = allocBytes(buf);
            const run = (h) => {
                const resH = ex.frame_wasm_spline_outline_apply(h >>> 0, pIn, buf.byteLength);
                if (!resH) {
                    const msg = lastError();
                    const e = new Error(msg);
                    e.code = msg;
                    throw e;
                }
                return takeBytesHandle(resH);
            };
            let bytes;
            try {
                const handle = prepared?._handle || 0;
                try {
                    bytes = run(handle);
                } catch (e) {
                    if (e.code === 'OUTLINE_CAGE_HANDLE_EVICTED' && prepared?._data) {
                        const re = api.splineOutlinePrepare(prepared._data, prepared._segmentIds, prepared._options, prepared._flexible);
                        prepared._handle = re._handle;
                        bytes = run(prepared._handle);
                    } else {
                        throw e;
                    }
                }
            } finally {
                ex.frame_wasm_free(pIn);
            }
            return unpackSoxo(bytes);
        },

        surfaceDistribute(positions, indices, count, seed) {
            const posF32 = positions instanceof Float32Array ? positions : Float32Array.from(positions);
            const idxU32 = indices instanceof Uint32Array ? indices : Uint32Array.from(indices);
            const pPos = allocBytes(posF32);
            const pIdx = allocBytes(idxU32);
            try {
                const raw = takeBytesHandle(ex.frame_wasm_surface_distribute(pPos, (posF32.length / 3) >>> 0, pIdx, idxU32.length >>> 0, count >>> 0, seed >>> 0));
                const f = new Float64Array(raw.buffer, raw.byteOffset, count * 6);
                const out = new Array(count);
                for (let i = 0; i < count; i++) {
                    const o = i * 6;
                    out[i] = { point: [f[o], f[o + 1], f[o + 2]], normal: [f[o + 3], f[o + 4], f[o + 5]] };
                }
                return out;
            } finally {
                ex.frame_wasm_free(pIdx);
                ex.frame_wasm_free(pPos);
            }
        },

        surfaceRecognize(positions, indices, options = {}) {
            const isF64 = positions instanceof Float64Array || Array.isArray(positions);
            const posArr = isF64
                ? (positions instanceof Float64Array ? positions : Float64Array.from(positions || []))
                : (positions instanceof Float32Array ? positions : Float32Array.from(positions || []));
            const idxU32 = indices instanceof Uint32Array ? indices : Uint32Array.from(indices || []);
            const optBuf = packSrg1Options(options);
            const pPos = posArr.length ? allocBytes(posArr) : 0;
            const pIdx = idxU32.length ? allocBytes(idxU32) : 0;
            const pOpt = optBuf.byteLength ? allocBytes(optBuf) : 0;
            try {
                const h = ex.frame_wasm_surface_recognize(
                    pPos, (posArr.length / 3) >>> 0, isF64 ? 1 : 0,
                    pIdx, idxU32.length >>> 0,
                    pOpt, optBuf.byteLength >>> 0
                );
                if (!h) throw new Error(lastError());
                return unpackSrgo(takeBytesHandle(h));
            } finally {
                if (pOpt) ex.frame_wasm_free(pOpt);
                if (pIdx) ex.frame_wasm_free(pIdx);
                if (pPos) ex.frame_wasm_free(pPos);
            }
        },

        // --- Phase 3a-2: Earcut, SurfacePatch, SurfaceBuilder, SplineSurface, SourceAccuracy & SplineAuthoring ---
        earcut2D(coords, holeIndices = null) {
            const cArr = coords instanceof Float64Array ? coords : Float64Array.from(coords || []);
            const hArr = holeIndices && holeIndices.length
                ? (holeIndices instanceof Uint32Array ? holeIndices : Uint32Array.from(holeIndices))
                : null;
            const pC = cArr.length ? allocBytes(cArr) : 0;
            const pH = hArr && hArr.length ? allocBytes(hArr) : 0;
            try {
                const raw = takeBytesHandle(ex.frame_wasm_earcut_2d(pC, cArr.length >>> 0, pH, hArr ? hArr.length >>> 0 : 0));
                return raw.byteLength ? new Uint32Array(raw.buffer, raw.byteOffset, raw.byteLength >>> 2).slice() : new Uint32Array(0);
            } finally {
                if (pH) ex.frame_wasm_free(pH);
                if (pC) ex.frame_wasm_free(pC);
            }
        },

        surfacePatchCreateRaw(spi1Bytes) {
            const bytes = runBytePacket(ex.frame_wasm_surface_patch_create, spi1Bytes);
            return unpackSpo1(bytes, spi1Bytes);
        },

        surfacePatchCreate(edges, options = {}) {
            const spi1 = packSpi1(edges, options);
            return api.surfacePatchCreateRaw(spi1);
        },

        surfacePatchFree(handleOrPatch) {
            const h = typeof handleOrPatch === 'number' ? handleOrPatch : (handleOrPatch?._handle || handleOrPatch?.handle || 0);
            return h ? ex.frame_wasm_surface_patch_free(h >>> 0) !== 0 : false;
        },

        surfacePatchEval(handle, u, v, out = null, offset = 0) {
            ensureSplineScratch(512);
            if (!ex.frame_wasm_surface_patch_eval(handle >>> 0, +u, +v, splineCpPtr)) {
                const msg = lastError();
                const e = new Error(msg);
                e.code = msg;
                throw e;
            }
            const f = new Float64Array(mem.buffer, splineCpPtr, 3);
            if (out) { out[offset] = f[0]; out[offset + 1] = f[1]; out[offset + 2] = f[2]; return out; }
            return [f[0], f[1], f[2]];
        },

        surfacePatchDiff(handle, u, v) {
            ensureSplineScratch(512);
            if (!ex.frame_wasm_surface_patch_diff(handle >>> 0, +u, +v, splineCpPtr)) {
                const msg = lastError();
                const e = new Error(msg);
                e.code = msg;
                throw e;
            }
            const f = new Float64Array(mem.buffer, splineCpPtr, 9);
            return {
                p: [f[0], f[1], f[2]],
                du: [f[3], f[4], f[5]],
                dv: [f[6], f[7], f[8]],
            };
        },

        surfacePatchTransverse(handle, sideIdx, nativeT, out = null, offset = 0) {
            ensureSplineScratch(512);
            if (!ex.frame_wasm_surface_patch_transverse(handle >>> 0, sideIdx >>> 0, +nativeT, splineCpPtr)) {
                const msg = lastError();
                const e = new Error(msg);
                e.code = msg;
                throw e;
            }
            const f = new Float64Array(mem.buffer, splineCpPtr, 3);
            if (out) { out[offset] = f[0]; out[offset + 1] = f[1]; out[offset + 2] = f[2]; return out; }
            return [f[0], f[1], f[2]];
        },

        surfacePatchEnclosure(handle) {
            ensureSplineScratch(512);
            const rc = ex.frame_wasm_surface_patch_enclosure(handle >>> 0, splineCpPtr);
            if (rc === 2) return null;
            if (!rc) {
                const msg = lastError();
                const e = new Error(msg);
                e.code = msg;
                throw e;
            }
            const f = new Float64Array(mem.buffer, splineCpPtr, 6);
            return { min: [f[0], f[1], f[2]], max: [f[3], f[4], f[5]] };
        },

        surfaceBuilderCell(cell, opts = {}) {
            const buf = packSbc1(cell, opts);
            const bytes = runBytePacket(ex.frame_wasm_surface_builder_cell, buf);
            return unpackSbco(bytes, cell.edges, !!(cell.preview || opts.preview));
        },

        classifySurfaceCell(edges, planar) {
            const buf = new Uint8Array(5 + 4 * 4 * 24);
            const d = new DataView(buf.buffer);
            let o = 0;
            buf[o++] = 0x53; buf[o++] = 0x43; buf[o++] = 0x43; buf[o++] = 0x31; // "SCC1"
            buf[o++] = planar ? 1 : 0;
            for (let i = 0; i < 4; i++) {
                for (let k = 0; k < 4; k++) {
                    const p = edges[i][k];
                    d.setFloat64(o, +p[0], true); o += 8;
                    d.setFloat64(o, +p[1], true); o += 8;
                    d.setFloat64(o, +p[2], true); o += 8;
                }
            }
            const bytes = runBytePacket(ex.frame_wasm_spline_classify_cell, buf);
            if (bytes.byteLength === 4 && bytes[0] === 0x53 && bytes[1] === 0x43 && bytes[2] === 0x43 && bytes[3] === 0x30) {
                return null;
            }
            const rd = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
            if (bytes.byteLength < 7 || rd.getUint32(0, true) !== 0x4f434353) throw new Error('Invalid SCCO response');
            const mode = bytes[4];
            const base = bytes[5];
            const fl = bytes[6];
            const out = { edges, mode, base };
            if (fl & 1) out.w = [rd.getFloat64(7, true), rd.getFloat64(15, true), rd.getFloat64(23, true), rd.getFloat64(31, true)];
            if (fl & 2) out.flat = true;
            return out;
        },

        triangulatePlanar(loops, fillSides, outIndices = null, outUv = null) {
            let totalPts = 0;
            for (const lp of loops) totalPts += lp.samples.length;
            const buf = new Uint8Array(9 + loops.length * 4 + totalPts * 28);
            const d = new DataView(buf.buffer);
            let o = 0;
            buf[o++] = 0x53; buf[o++] = 0x54; buf[o++] = 0x50; buf[o++] = 0x31; // "STP1"
            buf[o++] = outUv ? 1 : 0;
            d.setUint32(o, loops.length >>> 0, true); o += 4;
            for (const lp of loops) {
                const len = lp.samples.length;
                d.setUint32(o, len >>> 0, true); o += 4;
                for (let j = 0; j < len; j++) {
                    const p = lp.samples[j].p;
                    d.setFloat64(o, +p[0], true); o += 8;
                    d.setFloat64(o, +p[1], true); o += 8;
                    d.setFloat64(o, +p[2], true); o += 8;
                    d.setUint32(o, lp.keys[j] >>> 0, true); o += 4;
                }
            }
            const bytes = runBytePacket(ex.frame_wasm_spline_triangulate_planar, buf);
            const rd = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
            if (bytes.byteLength < 20 || rd.getUint32(0, true) !== 0x4f505453) throw new Error('Invalid STPO response');
            let ro = 4;
            const triIdxCount = rd.getUint32(ro, true); ro += 4;
            const tris = triIdxCount ? new Uint32Array(bytes.slice(ro, ro + triIdxCount * 4).buffer) : new Uint32Array(0);
            ro += triIdxCount * 4;
            const preservedCollinearSamples = rd.getUint32(ro, true); ro += 4;
            const boundaryChordSplits = rd.getUint32(ro, true); ro += 4;
            const uvCount = rd.getUint32(ro, true); ro += 4;
            if (outIndices) {
                for (let i = 0; i < tris.length; i++) outIndices.push(tris[i]);
            }
            if (outUv && uvCount) {
                const flatIds = new Uint32Array(bytes.slice(ro, ro + uvCount * 4).buffer);
                ro += uvCount * 4;
                const flatUv = new Float64Array(bytes.slice(ro, ro + uvCount * 16).buffer);
                for (let i = 0; i < uvCount; i++) {
                    const wid = flatIds[i];
                    outUv[2 * wid] = flatUv[2 * i];
                    outUv[2 * wid + 1] = flatUv[2 * i + 1];
                }
            }
            return {
                builder: 'frame-planar',
                algorithm: 'planar-even-odd',
                sides: fillSides,
                loops: loops.length,
                holes: loops.length - 1,
                boundary: totalPts,
                interior: 0,
                triangles: triIdxCount / 3,
                preservedCollinearSamples,
                boundaryChordSplits,
                indices: tris,
            };
        },

        orientSurface(positions, indices, closed, flips = null, faceGroups = null) {
            const isF32 = positions instanceof Float32Array;
            const posArr = isF32 ? positions : (positions instanceof Float64Array ? positions : Float64Array.from(positions || []));
            const idxArr = indices instanceof Uint32Array ? indices : Uint32Array.from(indices || []);
            const vertCount = (posArr.length / 3) >>> 0;
            const triCount = (idxArr.length / 3) >>> 0;
            const flArr = flips ? (flips instanceof Uint8Array ? flips : Uint8Array.from(flips)) : null;
            const grArr = faceGroups ? (faceGroups instanceof Int32Array ? faceGroups : Int32Array.from(faceGroups)) : null;
            ensureSplineScratch(512);
            const pPos = allocBytes(posArr);
            const pIdx = allocBytes(idxArr);
            const pFlips = flArr ? allocBytes(flArr) : 0;
            const pGr = grArr ? allocBytes(grArr) : 0;
            try {
                if (!ex.frame_wasm_spline_orient_surface(
                    pPos, vertCount, isF32 ? 0 : 1,
                    pIdx, triCount, closed ? 1 : 0,
                    pFlips, pGr, grArr ? 1 : 0, splineCpPtr
                )) {
                    throw new Error(lastError());
                }
                const outIdx = new Uint32Array(mem.buffer, pIdx, idxArr.length);
                if (indices instanceof Uint32Array) {
                    indices.set(outIdx);
                } else {
                    for (let i = 0; i < outIdx.length; i++) indices[i] = outIdx[i];
                }
                if (flips && pFlips) {
                    const outFl = new Uint8Array(mem.buffer, pFlips, triCount);
                    if (flips instanceof Uint8Array) flips.set(outFl);
                    else for (let i = 0; i < triCount; i++) flips[i] = outFl[i];
                }
                const rep = new Float64Array(mem.buffer, splineCpPtr, 6);
                return {
                    boundaryEdges: rep[0],
                    nonManifoldEdges: rep[1],
                    windingErrors: rep[2],
                    degenerate: rep[3],
                    volume: rep[4],
                    components: rep[5],
                };
            } finally {
                if (pGr) ex.frame_wasm_free(pGr);
                if (pFlips) ex.frame_wasm_free(pFlips);
                ex.frame_wasm_free(pIdx);
                ex.frame_wasm_free(pPos);
            }
        },

        buildSplineCell(data, fill, angle = 10, sampleSegment = null, preview = false, creaseEdges = null) {
            const packed = packSbl1(data, fill, angle, sampleSegment, preview, creaseEdges);
            const bytes = runBytePacket(ex.frame_wasm_spline_build_cell, packed.buf);
            return unpackSblo(bytes, packed.sIdNames);
        },

        buildSplineSurface(data, opts = {}) {
            const t0 = performance.now();
            const packed = packSbf1(data, opts);
            const bytes = runBytePacket(ex.frame_wasm_spline_build_surface, packed.buf);
            return unpackSbfo(bytes, data, opts.cells || null, performance.now() - t0);
        },

        sourceAccuracyWorker(state) {
            const fills = state?.cells?.fills || [];
            if (fills.length > 4096 || Object.keys(state?.data?.segments || {}).length * 12 > 65536) {
                return { version: 1, reference: 'cubic-surface-complex', surfaceCertified: false, surfaceError: null, tessellationError: null, numericError: null, solidEnvelopeCertified: false, reason: 'SOURCE_ACCURACY_WORK_LIMIT' };
            }
            const buf = packSac1Worker(state);
            const bytes = runBytePacket(ex.frame_wasm_source_accuracy, buf);
            return unpackSaco(bytes, (i, proof) => {
                const cell = state.parts?.[i]?.cell;
                if (cell && !cell.planarAccuracy) cell.planarAccuracy = proof;
            });
        },

        sourceAccuracyFastPatch(data, resolvedCells, edgeMap, edgeSubdivs, mode = 'cad', localBounds = null, planarProofCache = null, cellSigs = null) {
            const fills = resolvedCells?.fills || [];
            if (!fills.length || fills.length > 4096 || Object.keys(data?.segments || {}).length * 12 > 65536) {
                return { version: 1, reference: 'cubic-surface-complex', surfaceCertified: false, surfaceError: null, tessellationError: null, numericError: null, solidEnvelopeCertified: false, reason: fills.length ? 'SOURCE_ACCURACY_WORK_LIMIT' : 'SOURCE_EMPTY' };
            }
            const buf = packSac1FastPatch(data, fills, edgeMap, edgeSubdivs, mode, localBounds, planarProofCache, cellSigs);
            const bytes = runBytePacket(ex.frame_wasm_source_accuracy, buf);
            return unpackSaco(bytes, (i, proof) => {
                const sig = cellSigs?.[i];
                if (sig && planarProofCache) planarProofCache.set(sig, proof);
            });
        },

        splineDeleteElements(data, opts = {}) {
            const buf = packSdl1(data, opts);
            const bytes = runBytePacket(ex.frame_wasm_spline_delete_elements, buf);
            return unpackSdlo(bytes);
        },

        splineWeldVertices(data, target, source) {
            const buf = packSwl1(data, target, source);
            const bytes = runBytePacket(ex.frame_wasm_spline_weld_vertices, buf);
            return unpackSwlo(bytes);
        },

        splineSetSoft(data, vertices, soft = true, anchor = null) {
            return api.splineTangents(data, vertices, soft ? 'soft' : 'hard', anchor);
        },
        splineTangents(data, vertices, action, anchor = null) {
            if (!['soft', 'hard', 'equal'].includes(action)) throw new Error('Unknown spline tangent action');
            const buf = packSsf1(data, vertices, action, anchor);
            const bytes = runBytePacket(ex.frame_wasm_spline_set_soft, buf);
            return unpackSsfo(bytes);
        },

        splineSetSegmentsAsSequence(data, segments) {
            const buf = packSsq1(data, segments);
            const bytes = runBytePacket(ex.frame_wasm_spline_set_sequence, buf);
            return unpackSsqo(bytes);
        },

        splineResolveTopology(data) {
            const buf = packSto1(data);
            const bytes = runBytePacket(ex.frame_wasm_spline_resolve_topology, buf);
            return unpackStoo(bytes);
        },

        splineValidate(data) {
            const buf = packSvl1(data);
            const bytes = runBytePacket(ex.frame_wasm_spline_validate, buf);
            return unpackSvlo(bytes);
        },

        clearanceClosest(setA, setB, opts = {}) {
            const bytes = runClearance(setA, setB, opts, false);
            const d2 = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
            if (bytes.byteLength < 13 || d2.getUint32(0, true) !== 0x4f434c43) throw new Error('Invalid CLCO response');
            const ref = { o: 4 };
            const r32 = () => { const v = d2.getUint32(ref.o, true); ref.o += 4; return v; };
            const r64 = () => { const v = d2.getFloat64(ref.o, true); ref.o += 8; return v; };
            const rStr = () => { const n = r32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
            const fl = bytes[ref.o++], count = fl & 128 ? r64 : r32;
            const distance = r64();
            const pointA = [r64(), r64(), r64()];
            const pointB = [r64(), r64(), r64()];
            return {
                valid: (fl & 1) !== 0, intersecting: (fl & 2) !== 0, distance, pointA, pointB,
                idA: rStr(), idB: rStr(), occurrenceA: rStr(), occurrenceB: rStr(),
                triA: r32(), triB: r32(), pairsChecked: count(), excludedPairs: count(),
            };
        },

        clearanceSwept(movingSet, staticSet, opts = {}) {
            const bytes = runClearance(movingSet, staticSet, opts, true);
            const d2 = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
            if (bytes.byteLength < 13 || d2.getUint32(0, true) !== 0x4f534c43) throw new Error('Invalid CLSO response');
            const ref = { o: 4 };
            const r32 = () => { const v = d2.getUint32(ref.o, true); ref.o += 4; return v; };
            const r64 = () => { const v = d2.getFloat64(ref.o, true); ref.o += 8; return v; };
            const rStr = () => { const n = r32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
            const rCt = () => {
                const f = bytes[ref.o++];
                return {
                    hit: (f & 1) !== 0, intersecting: (f & 2) !== 0,
                    travel: r64(), distance: r64(),
                    pointA: [r64(), r64(), r64()], pointB: [r64(), r64(), r64()],
                    fromId: rStr(), toId: rStr(), fromOccurrence: rStr(), toOccurrence: rStr(),
                };
            };
            const fl = bytes[ref.o++], count = fl & 128 ? r64 : r32;
            return {
                valid: (fl & 1) !== 0, clear: (fl & 2) !== 0,
                pairsChecked: count(), excludedPairs: count(),
                travelMin: r64(), travelMax: r64(), clearanceMargin: r64(),
                firstContact: rCt(), minClearance: rCt(),
            };
        },

        beltRoute(input = {}, buildMode = 0) {
            const hasS = Array.isArray(input.startAttachment) && input.startAttachment.length >= 3;
            const hasE = Array.isArray(input.endAttachment) && input.endAttachment.length >= 3;
            const rollers = (input.rollers || []).map((rl) => ({
                idB: textEncoder.encode(String(rl?.id ?? '')),
                center: rl?.center || [0, 0, 0],
                axis: rl?.axis || [0, 1, 0],
                pitchRadius: rl?.pitchRadius ?? 10,
                side: rl?.side === 'back' ? 1 : 0,
                wrapSign: Math.trunc(+rl?.wrapSign || 0),
                twistAfterDeg: rl?.twistAfterDeg ?? rl?.twistDeg ?? 0,
            }));
            let sz = 6 + (hasS ? 24 : 0) + (hasE ? 24 : 0) + 40 + 4;
            for (const rl of rollers) sz += 4 + rl.idB.byteLength + 24 + 24 + 8 + 1 + 4 + 8;
            const buf = new Uint8Array(sz);
            const d = new DataView(buf.buffer);
            let o = 0;
            const wS = (b) => { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; };
            const w3 = (v) => { d.setFloat64(o, +v[0] || 0, true); o += 8; d.setFloat64(o, +v[1] || 0, true); o += 8; d.setFloat64(o, +v[2] || 0, true); o += 8; };
            buf[o++] = 0x42; buf[o++] = 0x4c; buf[o++] = 0x54; buf[o++] = 0x31;
            buf[o++] = (input.closed ? 1 : 0) | (hasS ? 2 : 0) | (hasE ? 4 : 0);
            buf[o++] = buildMode & 255;
            if (hasS) w3(input.startAttachment);
            if (hasE) w3(input.endAttachment);
            const sec = input.section || {};
            d.setFloat64(o, sec.width ?? 15, true); o += 8;
            d.setFloat64(o, sec.backingOffset ?? 1.38, true); o += 8;
            d.setFloat64(o, sec.tipOffset ?? 2.42, true); o += 8;
            d.setFloat64(o, input.initialTwistDeg ?? 0, true); o += 8;
            d.setFloat64(o, input.approxAngleDeg ?? 5, true); o += 8;
            d.setUint32(o, rollers.length >>> 0, true); o += 4;
            for (const rl of rollers) {
                wS(rl.idB); w3(rl.center); w3(rl.axis);
                d.setFloat64(o, rl.pitchRadius, true); o += 8;
                buf[o++] = rl.side;
                d.setInt32(o, rl.wrapSign | 0, true); o += 4;
                d.setFloat64(o, rl.twistAfterDeg, true); o += 8;
            }
            const bytes = runBytePacket(ex.frame_wasm_belt_route, buf);
            const d2 = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
            if (bytes.byteLength < 13 || d2.getUint32(0, true) !== 0x4f544c42) throw new Error('Invalid BLTO response');
            const ref = { o: 4 };
            const r32 = () => { const v = d2.getUint32(ref.o, true); ref.o += 4; return v; };
            const ri32 = () => { const v = d2.getInt32(ref.o, true); ref.o += 4; return v; };
            const r64 = () => { const v = d2.getFloat64(ref.o, true); ref.o += 8; return v; };
            const rStr = () => { const n = r32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
            const fl = bytes[ref.o++];
            const error = rStr();
            const out = {
                ok: (fl & 1) !== 0, closed: (fl & 2) !== 0, error,
                pitchLengthMm: r64(), totalWrapDeg: r64(), totalArcMm: r64(), totalSpanMm: r64(),
                section: { width: r64(), backingOffset: r64(), tipOffset: r64() },
                rollers: [], spans: [], cage: null,
            };
            const rc = r32();
            for (let i = 0; i < rc; i++) {
                out.rollers.push({
                    id: rStr(), center: [r64(), r64(), r64()], axis: [r64(), r64(), r64()],
                    pitchRadius: r64(), side: bytes[ref.o++] === 1 ? 'back' : 'tooth', wrapSign: ri32(),
                    entryPoint: [r64(), r64(), r64()], exitPoint: [r64(), r64(), r64()],
                    entryRadial: [r64(), r64(), r64()], exitRadial: [r64(), r64(), r64()],
                    wrapAngleDeg: r64(), arcLengthMm: r64(),
                });
            }
            const sc = r32();
            for (let i = 0; i < sc; i++) {
                out.spans.push({
                    fromId: rStr(), toId: rStr(),
                    startPoint: [r64(), r64(), r64()], endPoint: [r64(), r64(), r64()],
                    direction: [r64(), r64(), r64()], lengthMm: r64(), twistDeg: r64(),
                    crossed: bytes[ref.o++] !== 0,
                    startToothDir: [r64(), r64(), r64()], endToothDir: [r64(), r64(), r64()],
                    startWidthDir: [r64(), r64(), r64()], endWidthDir: [r64(), r64(), r64()],
                });
            }
            if (fl & 4) {
                const c = readCageRecord(bytes, d2, ref);
                const cc = r32();
                if (cc > 0) {
                    const fills = new Array(cc);
                    for (let i = 0; i < cc; i++) {
                        const gk = bytes[ref.o++], pf = bytes[ref.o++], lc = r32(), loops = new Array(lc);
                        for (let j = 0; j < lc; j++) {
                            const ec = r32(), lp = new Array(ec);
                            for (let k = 0; k < ec; k++) {
                                const ei = r32();
                                lp[k] = { edge: c.sIds[ei], reversed: bytes[ref.o++] !== 0 };
                            }
                            loops[j] = lp;
                        }
                        fills[i] = { id: i + 1, planar: (pf & 2) !== 0, sides: loops[0] ? loops[0].length : 0, loops, grid: gk === 2 ? 'lathe' : gk === 1 ? 'sweep' : undefined };
                    }
                    c.cage.sourceCells = fills;
                }
                out.cage = c.cage;
            }
            return out;
        },

        stockAudit(sheet = {}) {
            const sIdB = textEncoder.encode(String(sheet.id ?? ''));
            const sNameB = textEncoder.encode(String(sheet.name ?? ''));
            const prepRec = (data) => {
                const r = encodeCageRecord(data || {});
                r.version = data?.version || 4;
                r.nextId = data?.next || data?.nextId || 1;
                r.approxAngle = data?.approximation?.angle;
                return r;
            };
            const sRec = prepRec(sheet.sheetCage);
            const sWm = sheet.worldMatrix && sheet.worldMatrix.length === 16 ? sheet.worldMatrix : [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];
            const contours = (sheet.contours || []).map((c) => {
                const idB = textEncoder.encode(String(c.id ?? ''));
                const nameB = textEncoder.encode(String(c.name ?? ''));
                const cids = (c.consumerIds || []).map((s) => textEncoder.encode(String(s)));
                const rec = prepRec(c.cage);
                const wm = c.worldMatrix && c.worldMatrix.length === 16 ? c.worldMatrix : [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];
                let csz = 8 + idB.byteLength + nameB.byteLength + 8 + 8 + 128 + rec.size;
                for (const b of cids) csz += 4 + b.byteLength;
                return { idB, nameB, cids, rec, wm, cs: Number.isFinite(+c.coordScale) ? +c.coordScale : 1, cc: (c.consumerCount ?? cids.length) >>> 0, csz };
            });
            let sz = 4 + 8 + sIdB.byteLength + sNameB.byteLength + 1 + 24 + 128 + sRec.size + 4;
            for (const c of contours) sz += c.csz;
            const buf = new Uint8Array(sz);
            const d = new DataView(buf.buffer);
            let o = 0;
            const wS = (b) => { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; };
            buf[o++] = 0x53; buf[o++] = 0x54; buf[o++] = 0x4b; buf[o++] = 0x31;
            wS(sIdB); wS(sNameB); buf[o++] = sheet.checkSheetEdge ? 1 : 0;
            d.setFloat64(o, Number.isFinite(+sheet.coordScale) ? +sheet.coordScale : 1, true); o += 8;
            d.setFloat64(o, Number.isFinite(+sheet.cutterAllowanceMm) ? +sheet.cutterAllowanceMm : 0, true); o += 8;
            d.setFloat64(o, Number.isFinite(+sheet.edgeAllowanceMm) ? +sheet.edgeAllowanceMm : 0, true); o += 8;
            for (let k = 0; k < 16; k++) { d.setFloat64(o, +sWm[k] || 0, true); o += 8; }
            o = writeCageRecord(buf, d, o, sRec);
            d.setUint32(o, contours.length >>> 0, true); o += 4;
            for (const c of contours) {
                wS(c.idB); wS(c.nameB); d.setFloat64(o, c.cs, true); o += 8;
                d.setUint32(o, c.cc, true); o += 4;
                d.setUint32(o, c.cids.length >>> 0, true); o += 4;
                for (const b of c.cids) wS(b);
                for (let k = 0; k < 16; k++) { d.setFloat64(o, +c.wm[k] || 0, true); o += 8; }
                o = writeCageRecord(buf, d, o, c.rec);
            }
            const bytes = runBytePacket(ex.frame_wasm_stock_audit, buf);
            const d2 = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
            if (bytes.byteLength < 13 || d2.getUint32(0, true) !== 0x4f4b5453) throw new Error('Invalid STKO response');
            const ref = { o: 4 };
            const r32 = () => { const v = d2.getUint32(ref.o, true); ref.o += 4; return v; };
            const r64 = () => { const v = d2.getFloat64(ref.o, true); ref.o += 8; return v; };
            const rStr = () => { const n = r32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
            const ok = bytes[ref.o++] !== 0;
            const error = rStr(), id = rStr(), name = rStr();
            const out = {
                ok, error, id, name,
                sheetAreaMm2: r64(), sheetWidthMm: r64(), sheetHeightMm: r64(),
                installedAreaMm2: r64(), spareAreaMm2: r64(), totalUsedAreaMm2: r64(), wasteAreaMm2: r64(),
                installedYieldPct: r64(), spareYieldPct: r64(), totalYieldPct: r64(),
                installedCount: r32(), spareCount: r32(),
                cutterAllowanceMm: r64(), edgeAllowanceMm: r64(), minContourGapMm: r64(),
                contours: [], clearanceViolations: [],
            };
            const cc = r32();
            for (let i = 0; i < cc; i++) {
                const cid = rStr(), cname = rStr(), areaMm2 = r64(), perimeterMm = r64(), widthMm = r64(), heightMm = r64();
                const minGapToPeerMm = r64(), minGapToEdgeMm = r64(), fl = bytes[ref.o++], consumerCount = r32(), cn = r32();
                const consumerIds = [];
                for (let j = 0; j < cn; j++) consumerIds.push(rStr());
                out.contours.push({
                    id: cid, name: cname, areaMm2, perimeterMm, widthMm, heightMm, minGapToPeerMm, minGapToEdgeMm,
                    consumed: (fl & 1) !== 0, spare: (fl & 2) !== 0, outOfBounds: (fl & 4) !== 0, consumerCount, consumerIds,
                });
            }
            const vc = r32();
            for (let i = 0; i < vc; i++) {
                out.clearanceViolations.push({
                    kind: rStr(), idA: rStr(), nameA: rStr(), idB: rStr(), nameB: rStr(),
                    gapMm: r64(), requiredMm: r64(), overlapping: bytes[ref.o++] !== 0,
                    pointA: [r64(), r64(), r64()], pointB: [r64(), r64(), r64()],
                });
            }
            return out;
        },

        splineExtrude(data, opts = {}) {
            const rec = encodeCageRecord(data || {});
            rec.version = data?.version || 4;
            rec.nextId = data?.next || data?.nextId || 1;
            rec.approxAngle = data?.approximation?.angle;
            const ci = encodeCageCellsInfo(data, rec.sIdx);
            const mapIds = (arr, map) => {
                const out = [];
                for (const x of (arr || [])) {
                    if (typeof x === 'number') { if (Number.isInteger(x) && x >= 0 && x <= 0xffffffff) out.push(x >>> 0); }
                    else if (map.has(x)) out.push(map.get(x));
                }
                return out;
            };
            const selV = mapIds(opts.selVerts, rec.vIdx);
            const selS = mapIds(opts.selSegs, rec.sIdx);
            const selC = (opts.selCells || []).filter((c) => Number.isInteger(c) && c >= 0 && c <= 0xffffffff).map((c) => c >>> 0);
            const hasShift = Array.isArray(opts.shift) && opts.shift.length >= 3;
            const sz = 32 + rec.size + ci.size + 12 + (selV.length + selS.length + selC.length) * 4;
            const buf = new Uint8Array(sz);
            const dv = new DataView(buf.buffer);
            let o = 0;
            buf[o++] = 0x53; buf[o++] = 0x45; buf[o++] = 0x58; buf[o++] = 0x31;
            buf[o++] = (opts.extrude ? 1 : 0) | (opts.vertexMode ? 2 : 0) | (hasShift ? 4 : 0);
            buf[o++] = 0; buf[o++] = 0; buf[o++] = 0;
            dv.setFloat64(o, hasShift ? +opts.shift[0] : 0, true); o += 8;
            dv.setFloat64(o, hasShift ? +opts.shift[1] : 0, true); o += 8;
            dv.setFloat64(o, hasShift ? +opts.shift[2] : 0, true); o += 8;
            o = writeCageRecord(buf, dv, o, rec);
            o = writeCageCellsInfo(buf, dv, o, ci);
            const wU = (a) => { dv.setUint32(o, a.length >>> 0, true); o += 4; for (const v of a) { dv.setUint32(o, v >>> 0, true); o += 4; } };
            wU(selV); wU(selS); wU(selC);
            const bytes = runBytePacket(ex.frame_wasm_spline_extrude_v1, buf);
            const d2 = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
            if (bytes.byteLength < 9 || d2.getUint32(0, true) !== 0x4f584553) throw new Error('Invalid SEXO response');
            const ref = { o: 4 };
            const r32 = () => { const v = d2.getUint32(ref.o, true); ref.o += 4; return v; };
            const rStr = () => { const n = r32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
            const status = r32(), changed = bytes[ref.o++] !== 0, error = rStr();
            const c = readCageRecord(bytes, d2, ref);
            readCageCellsInfo(bytes, d2, ref, c.cage, c.sIds);
            const railCount = r32(), nCopies = r32(), edgeCopies = new Map();
            for (let i = 0; i < nCopies; i++) { const k = rStr(), v = rStr(); edgeCopies.set(k, v); }
            const nCap = r32(), capEdges = new Array(nCap);
            for (let i = 0; i < nCap; i++) capEdges[i] = rStr();
            const nSel = r32(), nextSelection = new Array(nSel);
            for (let i = 0; i < nSel; i++) nextSelection[i] = rStr();
            return { status, changed, error, data: c.cage, railCount, edgeCopies, capEdges, nextSelection };
        },

        morphAnchor(p, center, preferred = []) {
            return morphHelpers.morphAnchor(ex, allocBytes, takeBytesHandle, p, center, preferred);
        },
        morphFrame(p, center, excluded = [], allIds = null) {
            return morphHelpers.morphFrame(ex, allocBytes, takeBytesHandle, p, center, excluded, allIds);
        },
        morphRegion(p, ids, transform = {}, allIds = null) {
            return morphHelpers.morphRegion(ex, allocBytes, takeBytesHandle, p, ids, transform, allIds);
        },
        morphFit(p, target, ids) {
            return morphHelpers.morphFit(ex, allocBytes, takeBytesHandle, p, target, ids);
        },
        morphCapture(reference, target, q) {
            return morphHelpers.morphCapture(ex, allocBytes, takeBytesHandle, reference, target, q);
        },
        morphAdapt(model, next) {
            return morphHelpers.morphAdapt(ex, allocBytes, takeBytesHandle, model, next);
        },
        morphAdaptPolygon(beforeModel, beforeIds, positions, indices) {
            return morphHelpers.morphAdaptPolygon(ex, allocBytes, takeBytesHandle, beforeModel, beforeIds, positions, indices);
        },
        morphEvaluate(model, values = null) {
            return morphHelpers.morphEvaluate(ex, allocBytes, takeBytesHandle, model, values);
        },
        morphInverse(model, targets, options = {}) {
            return morphHelpers.morphInverse(ex, allocBytes, takeBytesHandle, model, targets, options);
        },
        morphPoseTracks(reference, channel) {
            return morphHelpers.morphPoseTracks(ex, allocBytes, takeBytesHandle, reference, channel);
        },
        morphBakeSkeleton(input) {
            return morphHelpers.morphBakeSkeleton(ex, allocBytes, takeBytesHandle, input);
        },
        morphPlan(opts = {}) {
            return morphHelpers.morphPlan(ex, allocBytes, takeBytesHandle, opts);
        },
        morphSyncTracks(model, poseIdx, tracks) {
            return morphHelpers.morphSyncTracks(ex, allocBytes, takeBytesHandle, model, poseIdx, tracks);
        },
        morphSkeletonPlan(opts = {}) {
            return morphHelpers.morphSkeletonPlan(ex, allocBytes, takeBytesHandle, opts);
        },
        decodeSvg, decode3mf, parseDxf, parseStep, decodeGltf, stlRecords,

        // --- Phase 5c-2: Single-Source Pure Math, Target Orientation, Animation & AuthorData ---
        evalExpression(source) {
            const raw = String(source);
            ensurePureAnimScratch(0, 0, 0);
            const { read, written } = textEncoder.encodeInto(raw, new Uint8Array(mem.buffer, paTextPtr, paTextCap));
            const bytes = read === raw.length ? null : textEncoder.encode(raw), p = bytes ? allocBytes(bytes) : 0;
            try {
                const ok = ex.frame_wasm_eval_expr(p || paTextPtr, bytes?.length ?? written, paOutValPtr);
                return ok ? new Float64Array(mem.buffer, paOutValPtr, 1)[0] : null;
            } finally { if (p) ex.frame_wasm_free(p); }
        },

        orientTargetWorldFrame(world16, pivot16 = null, goal3 = null, isCamera = false) {
            ensurePureAnimScratch(0, 0, 0);
            const f64 = new Float64Array(mem.buffer);
            f64.set(world16, paWorldPtr >>> 3);
            if (pivot16) f64.set(pivot16, paPivotPtr >>> 3);
            const ok = ex.frame_wasm_target_orient(
                paWorldPtr,
                pivot16 ? paPivotPtr : 0,
                goal3 ? 1 : 0,
                goal3 ? +goal3[0] : 0,
                goal3 ? +goal3[1] : 0,
                goal3 ? +goal3[2] : 0,
                isCamera ? 1 : 0,
                paOutMatPtr
            );
            if (!ok) throw new Error('orientTargetWorldFrame failed');
            return new Float64Array(mem.buffer, paOutMatPtr, 16).slice();
        },

        projectPoint(world, point3, isOrtho, eye3, right3, up3, forward3, param, rect4) {
            ensurePureAnimScratch(0, 0, 0);
            const f64 = new Float64Array(mem.buffer);
            let wPtr = 0;
            if (world) {
                wPtr = paWorldPtr;
                const w = paWorldPtr >>> 3;
                if (world.length === 12) { f64.set(world, w); }
                else {
                    f64[w] = world[0]; f64[w + 1] = world[1]; f64[w + 2] = world[2];
                    f64[w + 3] = world[4]; f64[w + 4] = world[5]; f64[w + 5] = world[6];
                    f64[w + 6] = world[8]; f64[w + 7] = world[9]; f64[w + 8] = world[10];
                    f64[w + 9] = world[12]; f64[w + 10] = world[13]; f64[w + 11] = world[14];
                }
            }
            const p = paProjPtr >>> 3;
            f64[p] = +point3[0]; f64[p + 1] = +point3[1]; f64[p + 2] = +point3[2];
            f64[p + 3] = isOrtho ? 1 : 0;
            f64[p + 4] = +eye3[0]; f64[p + 5] = +eye3[1]; f64[p + 6] = +eye3[2];
            f64[p + 7] = +right3[0]; f64[p + 8] = +right3[1]; f64[p + 9] = +right3[2];
            f64[p + 10] = +up3[0]; f64[p + 11] = +up3[1]; f64[p + 12] = +up3[2];
            f64[p + 13] = +forward3[0]; f64[p + 14] = +forward3[1]; f64[p + 15] = +forward3[2];
            f64[p + 16] = +param;
            f64[p + 17] = +rect4[0]; f64[p + 18] = +rect4[1]; f64[p + 19] = +rect4[2]; f64[p + 20] = +rect4[3];
            const ok = ex.frame_wasm_project_point_v1(wPtr, paProjPtr, paCtrlPtr);
            if (!ok) throw new Error('projectPoint failed');
            const out = new Float64Array(mem.buffer, paCtrlPtr, 6);
            return {
                point: [out[0], out[1], out[2]],
                screen: out[5] ? [out[3], out[4]] : null,
                visible: !!out[5]
            };
        },

        animAutoSlope(fPrev, vPrev, fCur, vCur, fNext, vNext) {
            return ex.frame_wasm_anim_auto_slope(+fPrev, +vPrev, +fCur, +vCur, +fNext, +vNext);
        },

        animBezierTime(x0, x1, x2, x3, targetF) {
            return ex.frame_wasm_anim_bezier_time(+x0, +x1, +x2, +x3, +targetF);
        },

        animEvalCubic(y0, y1, y2, y3, u) {
            return ex.frame_wasm_anim_eval_cubic(+y0, +y1, +y2, +y3, +u);
        },

        animSegmentControl(keys, segIdx) {
            const count = keys ? keys.length : 0;
            if (count < 2 || segIdx < 0 || segIdx + 1 >= count) return null;
            ensurePureAnimScratch(0, count, 0);
            packPlainAxisKeys(paKeysPtr, keys);
            if (!ex.frame_wasm_anim_segment_control(paKeysPtr, count >>> 0, segIdx >>> 0, paCtrlPtr)) return null;
            const f64 = new Float64Array(mem.buffer, paCtrlPtr, 8);
            return [f64[0], f64[1], f64[2], f64[3], f64[4], f64[5], f64[6], f64[7]];
        },

        animSampleBatch(keys, kind = 0, minVal = -Infinity, maxVal = Infinity, baseVal = 0, frames = []) {
            const kCount = keys ? keys.length : 0;
            const fCount = frames ? frames.length : 0;
            ensurePureAnimScratch(0, kCount, fCount);
            if (kCount) packPlainAxisKeys(paKeysPtr, keys);
            const f64 = new Float64Array(mem.buffer);
            const fOff = paFramesPtr >>> 3;
            for (let i = 0; i < fCount; i++) f64[fOff + i] = +frames[i];
            const kCode = typeof kind === 'number' ? kind : (kind === 'integer' ? 1 : kind === 'discrete' ? 2 : 0);
            if (!ex.frame_wasm_anim_sample_batch(
                kCount ? paKeysPtr : 0, kCount >>> 0, kCode >>> 0,
                minVal === null || minVal === undefined ? -Infinity : +minVal,
                maxVal === null || maxVal === undefined ? Infinity : +maxVal,
                +baseVal,
                fCount ? paFramesPtr : 0, fCount >>> 0,
                fCount ? paValuesPtr : 0
            )) {
                throw new Error('animSampleBatch failed');
            }
            return fCount ? new Float64Array(mem.buffer, paValuesPtr, fCount).slice() : new Float64Array(0);
        },

        animTimeline(op, state12, arg0 = 0, arg1 = 0, flags = 0) {
            ensurePureAnimScratch(0, 0, 0);
            const f64 = new Float64Array(mem.buffer);
            const off = paWorldPtr >>> 3;
            for (let i = 0; i < 12; i++) f64[off + i] = +(state12[i] ?? 0);
            const status = ex.frame_wasm_anim_timeline_v1(op >>> 0, paWorldPtr, +arg0, +arg1, flags >>> 0) >>> 0;
            const out = new Float64Array(mem.buffer, paWorldPtr, 12);
            for (let i = 0; i < 12; i++) state12[i] = out[i];
            return { status, physicsAction: state12[10] | 0, error: status === 0 || status === 1 ? '' : (lastError() || 'Invalid timeline operation') };
        },

        animApplyPsr(m16, psrMask, psr9) {
            ensurePureAnimScratch(0, 0, 0);
            const f64 = new Float64Array(mem.buffer);
            const l = paWorldPtr >>> 3, p = paPivotPtr >>> 3, o = paOutMatPtr >>> 3;
            f64[l] = m16[0]; f64[l + 1] = m16[1]; f64[l + 2] = m16[2];
            f64[l + 3] = m16[4]; f64[l + 4] = m16[5]; f64[l + 5] = m16[6];
            f64[l + 6] = m16[8]; f64[l + 7] = m16[9]; f64[l + 8] = m16[10];
            f64[l + 9] = m16[12]; f64[l + 10] = m16[13]; f64[l + 11] = m16[14];
            for (let i = 0; i < 9; i++) f64[p + i] = +(psr9[i] ?? 0);
            if (!ex.frame_wasm_anim_apply_psr_v1(paWorldPtr, psrMask >>> 0, paPivotPtr, paOutMatPtr)) return null;
            const r = new Float64Array(mem.buffer, paOutMatPtr, 12);
            return new Float64Array([
                r[0], r[1], r[2], 0, r[3], r[4], r[5], 0,
                r[6], r[7], r[8], 0, r[9], r[10], r[11], 1
            ]);
        },

        animPlanKey(opts = {}) {
            const ID16 = [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
            const opCode = { put: 0, delete: 1, insert: 2, editSpatialTangent: 3, commandTangents: 4, freeze: 5 }[opts.op] ?? 0;
            const tkCode = opts.trackKind === 'integer' ? 1 : opts.trackKind === 'discrete' ? 2 : 0;
            const modeCode = opts.interp === 'soft' ? 1 : opts.interp === 'step' ? 2 : 0;
            const psrGroup = opts.psrGroup === 'rotation' ? 1 : opts.psrGroup === 'scale' ? 2 : 0;
            const hasBase = Array.isArray(opts.baseVals);
            const flags = (opts.hasExplicitInterp ? 1 : 0) | (opts.isPsr ? 2 : 0) | (opts.isMorphPoseTrack ? 4 : 0) | (opts.checkPsrWorld ? 8 : 0) |
                (opts.morphEditActive ? 16 : 0) | (opts.hasRangeBounds ? 32 : 0) | (opts.independent ? 64 : 0) | (hasBase ? 128 : 0) | ((psrGroup & 3) << 8);
            const sideOrCmd = opts.op === 'commandTangents' ? ({ hard: 0, soft: 1, equal: 2 }[opts.tangentCmd] ?? 0) : (opts.side === 'in' ? 0 : 1);
            const axesIn = opts.axes || [[], [], []];
            const kc = [axesIn[0]?.length || 0, axesIn[1]?.length || 0, axesIn[2]?.length || 0];
            const bytes = 96 + (hasBase ? 24 : 0) + (opts.checkPsrWorld ? 192 : 0) + (kc[0] + kc[1] + kc[2]) * 64;
            const buf = new Uint8Array(bytes), dv = new DataView(buf.buffer);
            let o = 0;
            buf.set([0x41, 0x4E, 0x4B, 0x50], 0); o = 4;
            dv.setUint32(o, opCode, true); o += 4; dv.setUint32(o, flags, true); o += 4;
            buf[o++] = (opts.dims ?? 1) & 0xff; buf[o++] = tkCode; buf[o++] = modeCode; buf[o++] = sideOrCmd & 0xff;
            dv.setFloat64(o, +(opts.frame ?? 0), true); o += 8;
            dv.setFloat64(o, +(opts.endFrame ?? 120), true); o += 8;
            dv.setFloat64(o, opts.minVal == null ? -1e308 : +opts.minVal, true); o += 8;
            dv.setFloat64(o, opts.maxVal == null ? 1e308 : +opts.maxVal, true); o += 8;
            const vs = opts.values || [0, 0, 0];
            dv.setFloat64(o, +(vs[0] ?? 0), true); o += 8; dv.setFloat64(o, +(vs[1] ?? 0), true); o += 8; dv.setFloat64(o, +(vs[2] ?? 0), true); o += 8;
            dv.setUint32(o, (opts.axisMask ?? 7) >>> 0, true); o += 4;
            dv.setUint32(o, kc[0], true); o += 4; dv.setUint32(o, kc[1], true); o += 4; dv.setUint32(o, kc[2], true); o += 4;
            dv.setUint32(o, 0, true); o += 4; dv.setUint32(o, 0, true); o += 4;
            if (hasBase) { for (let i = 0; i < 3; i++) { dv.setFloat64(o, +(opts.baseVals[i] ?? 0), true); o += 8; } }
            const wM12 = m => {
                for (const idx of [0,1,2,4,5,6,8,9,10,12,13,14]) { dv.setFloat64(o, m[idx], true); o += 8; }
            };
            if (opts.checkPsrWorld) { wM12(opts.localMm || ID16); wM12(opts.parentWorldMm || ID16); }
            for (let a = 0; a < 3; a++) {
                for (let i = 0; i < kc[a]; i++) {
                    const k = axesIn[a][i], hTo = k.tout != null, hHo = k.hout != null, hTi = k.tin != null, hHi = k.hin != null;
                    dv.setFloat64(o, +k.frame, true); dv.setFloat64(o + 8, +k.value, true);
                    dv.setFloat64(o + 16, hTo ? +k.tout : 0, true); dv.setFloat64(o + 24, hHo ? +k.hout : 0, true);
                    dv.setFloat64(o + 32, hTi ? +k.tin : 0, true); dv.setFloat64(o + 40, hHi ? +k.hin : 0, true);
                    buf[o + 48] = typeof k.mode === 'number' ? k.mode : (k.mode === 'soft' ? 1 : k.mode === 'step' ? 2 : 0);
                    buf[o + 49] = k.auto ? 1 : 0; buf[o + 50] = hTo ? 1 : 0; buf[o + 51] = hHo ? 1 : 0; buf[o + 52] = hTi ? 1 : 0; buf[o + 53] = hHi ? 1 : 0;
                    o += 64;
                }
            }
            const p = allocBytes(buf);
            let raw;
            try { raw = takeBytesHandle(ex.frame_wasm_anim_plan_key_v1(p, bytes >>> 0)); } finally { ex.frame_wasm_free(p); }
            const rd = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
            if (rd.getUint32(0, true) !== 0x4F4B4E41) throw new Error('Invalid ANKO response');
            let ro = 4;
            const status = rd.getUint32(ro, true); ro += 4;
            const oc = [rd.getUint32(ro, true), rd.getUint32(ro + 4, true), rd.getUint32(ro + 8, true)]; ro += 12;
            const changedMask = rd.getUint32(ro, true); ro += 4;
            const nextEndFrame = rd.getFloat64(ro, true); ro += 8;
            const errLen = rd.getUint32(ro, true); ro += 4;
            const error = errLen ? textDecoder.decode(raw.subarray(ro, ro + errLen)) : ''; ro += errLen;
            ro = (ro + 7) & ~7;
            const axes = [[], [], []];
            for (let a = 0; a < 3; a++) {
                for (let i = 0; i < oc[a]; i++) {
                    const frame = rd.getFloat64(ro, true), value = rd.getFloat64(ro + 8, true);
                    const tout = rd.getFloat64(ro + 16, true), hout = rd.getFloat64(ro + 24, true);
                    const tin = rd.getFloat64(ro + 32, true), hin = rd.getFloat64(ro + 40, true);
                    const m = raw[ro + 48], auto = raw[ro + 49] !== 0;
                    const hTo = raw[ro + 50] !== 0, hHo = raw[ro + 51] !== 0, hTi = raw[ro + 52] !== 0, hHi = raw[ro + 53] !== 0;
                    ro += 64;
                    axes[a].push({ frame, value, mode: m === 1 ? 'soft' : m === 2 ? 'step' : 'hard', auto,
                        tout: hTo ? tout : null, hout: hHo ? hout : null, tin: hTi ? tin : null, hin: hHi ? hin : null });
                }
            }
            return { status, changedMask, nextEndFrame, error, axes };
        },

        curvesView(state8, openChannels, reqMask, reqAxes = null) {
            const ac = reqAxes ? reqAxes.length : 0;
            ensurePureAnimScratch(32 + ac * 4 + 16, 0, 0);
            const sPtr = (paTextPtr + 3) & ~3, aPtr = sPtr + 32;
            const u32 = new Uint32Array(mem.buffer);
            for (let i = 0; i < 8; i++) u32[(sPtr >>> 2) + i] = state8[i] >>> 0;
            for (let i = 0; i < ac; i++) u32[(aPtr >>> 2) + i] = reqAxes[i] >>> 0;
            const status = ex.frame_wasm_curves_view_v1(sPtr, openChannels >>> 0, reqMask >>> 0, ac ? aPtr : 0, ac >>> 0) >>> 0;
            const out = new Uint32Array(mem.buffer, sPtr, 8);
            for (let i = 0; i < 8; i++) state8[i] = out[i];
            return { status, error: status === 0 || status === 1 ? '' : (lastError() || 'Invalid curves view') };
        },

        physicsTopology(restPos, edges) {
            const vCount = (restPos.length / 3) | 0, eCount = (edges.length / 2) | 0;
            const f64 = restPos instanceof Float64Array ? restPos : Float64Array.from(restPos);
            const i32 = edges instanceof Int32Array ? edges : Int32Array.from(edges);
            const pPos = vCount ? allocBytes(new Uint8Array(f64.buffer, f64.byteOffset, f64.byteLength)) : 0;
            const pEdg = eCount ? allocBytes(new Uint8Array(i32.buffer, i32.byteOffset, i32.byteLength)) : 0;
            let raw;
            try { raw = takeBytesHandle(ex.frame_wasm_physics_topology_v1(pPos, vCount >>> 0, pEdg, eCount >>> 0)); }
            finally { if (pPos) ex.frame_wasm_free(pPos); if (pEdg) ex.frame_wasm_free(pEdg); }
            const rd = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
            if (rd.getUint32(0, true) !== 0x4F544850) throw new Error('Invalid PHTO response');
            const ec = rd.getUint32(4, true), bc = rd.getUint32(8, true), ac = rd.getUint32(12, true);
            let ro = 16;
            const restEdgeLen = new Float64Array(ec); for (let i = 0; i < ec; i++) { restEdgeLen[i] = rd.getFloat64(ro, true); ro += 8; }
            const bendPairs = new Int32Array(bc * 2); for (let i = 0; i < bc * 2; i++) { bendPairs[i] = rd.getInt32(ro, true); ro += 4; }
            const bendRestLen = new Float64Array(bc); for (let i = 0; i < bc; i++) { bendRestLen[i] = rd.getFloat64(ro, true); ro += 8; }
            const adjOffsets = new Uint32Array(vCount + 1); for (let i = 0; i <= vCount; i++) { adjOffsets[i] = rd.getUint32(ro, true); ro += 4; }
            const adjData = new Uint32Array(ac); for (let i = 0; i < ac; i++) { adjData[i] = rd.getUint32(ro, true); ro += 4; }
            ro = (ro + 7) & ~7;
            const starPairsFlat = new Int32Array(vCount * 2); for (let i = 0; i < vCount * 2; i++) { starPairsFlat[i] = rd.getInt32(ro, true); ro += 4; }
            return { restEdgeLen, bendPairs, bendRestLen, adjOffsets, adjData, starPairsFlat };
        },

        animBatchEncode(batch) {
            return morphHelpers.animBatchEncode(ex, allocBytes, takeBytesHandle, batch);
        },
        animBatchReplay(blob, inverse = false) {
            return morphHelpers.animBatchReplay(ex, allocBytes, takeBytesHandle, blob, inverse);
        },
        animTimedGraph(opts = {}) {
            return morphHelpers.animTimedGraph(ex, allocBytes, takeBytesHandle, opts);
        },
        physicsPlan(op, opts = {}) {
            return morphHelpers.physicsPlan(ex, allocBytes, takeBytesHandle, op, opts);
        },
        hashValidatePlan(opts = {}) {
            return morphHelpers.hashValidatePlan(ex, allocBytes, takeBytesHandle, opts);
        },
        hashIndexVersion(records) {
            return morphHelpers.hashIndexVersion(ex, allocBytes, takeBytesHandle, records);
        },
        hashIndexDiff(beforeRecs, beforeOwners, afterRecs, afterOwners) {
            return morphHelpers.hashIndexDiff(ex, allocBytes, takeBytesHandle, beforeRecs, beforeOwners, afterRecs, afterOwners);
        },
        exportSubsetPlan(opts = {}) {
            return morphHelpers.exportSubsetPlan(ex, allocBytes, takeBytesHandle, opts);
        },
        shareEncode(rawBytes, baseUrl = 'https://mozg4d.github.io/frame/') {
            return morphHelpers.shareEncode(ex, allocBytes, takeBytesHandle, rawBytes, baseUrl);
        },
        shareDecode(token, mode = 0) {
            return morphHelpers.shareDecode(ex, allocBytes, takeBytesHandle, token, mode);
        },
        filePolicy(op, opts = {}) {
            return morphHelpers.filePolicy(ex, allocBytes, takeBytesHandle, op, opts);
        },
        playerAssets(records) {
            return morphHelpers.playerAssets(ex, allocBytes, takeBytesHandle, records);
        },
        docSession(op, opts = {}) {
            return morphHelpers.docSession(ex, allocBytes, takeBytesHandle, op, opts);
        },
        pluginContract(op, fvBytes) {
            return morphHelpers.pluginContract(ex, allocBytes, takeBytesHandle, op, fvBytes);
        },
        sceneControl(op, opts = {}) {
            return morphHelpers.sceneControl(ex, allocBytes, takeBytesHandle, op, opts);
        },
        fieldDescriptorBatch(op, opts = {}) {
            return morphHelpers.fieldDescriptorBatch(ex, allocBytes, takeBytesHandle, op, opts);
        },
        viewShading(op, val = 0, token = '') {
            return morphHelpers.viewShading(ex, allocBytes, op, val, token);
        },
        viewCameraMath(op, vals) {
            return morphHelpers.viewCameraMath(ex, op, vals);
        },
        floatingOrigin(op, vals) {
            return morphHelpers.floatingOrigin(ex, op, vals);
        },
        planViewSet(opts = {}) {
            return morphHelpers.planViewSet(ex, allocBytes, takeBytesHandle, opts);
        },
        renderSettings(op, inVals, outLen = 8) {
            return morphHelpers.renderSettings(ex, op, inVals, outLen);
        },
        diagnosticsView(kind, opts = {}) {
            return morphHelpers.diagnosticsView(ex, allocBytes, takeBytesHandle, kind, opts);
        },
        editorSession() {
            const h = ex.frame_wasm_doc_session_default_v1() >>> 0;
            if (!h) throw new Error(lastError() || 'Failed to acquire default WASM document session');
            return h;
        },
        editorSessionCreate() {
            const h = ex.frame_wasm_doc_session_create_v1() >>> 0;
            if (!h) throw new Error(lastError() || 'Failed to create WASM document session');
            return h;
        },
        editorSessionDestroy(handle) {
            return ex.frame_wasm_doc_session_destroy_v1(handle >>> 0) !== 0;
        },
        editorSessionReset(handle) {
            if (!ex.frame_wasm_doc_session_reset_v1(handle >>> 0)) {
                throw new Error(lastError() || 'Invalid WASM document session');
            }
            return true;
        },
        editorSessionExec(handle, op, opts = {}, valuesCodec = null) {
            return morphHelpers.editorSessionExec(ex, allocBytes, takeBytesHandle, handle, op, opts, valuesCodec);
        },
        editorSessionMeshMeta(handle, op, entries = []) {
            return morphHelpers.editorSessionMeshMeta(ex, allocBytes, takeBytesHandle, handle, op, entries);
        },
        editorSessionViews(handle) {
            return morphHelpers.editorSessionViews(ex, mem, handle);
        },
        editorSessionDispatch(handle, cmdName, args, valuesCodec) {
            const cmdBytes = textEncoder.encode(String(cmdName || ''));
            const argsBytes = valuesCodec ? valuesCodec.encode(args ?? {}) : new Uint8Array(0);
            const cp = ex.frame_wasm_alloc(cmdBytes.length);
            const ap = argsBytes.length ? ex.frame_wasm_alloc(argsBytes.length) : 0;
            if (!cp || (argsBytes.length && !ap)) {
                if (cp) ex.frame_wasm_free(cp);
                if (ap) ex.frame_wasm_free(ap);
                throw new Error('WASM allocation failed');
            }
            let rh = 0;
            try {
                const u8 = new Uint8Array(mem.buffer);
                u8.set(cmdBytes, cp);
                if (ap) u8.set(argsBytes, ap);
                rh = ex.frame_wasm_doc_session_dispatch_v1(handle >>> 0, cp, cmdBytes.length, ap, argsBytes.length) >>> 0;
            } finally {
                ex.frame_wasm_free(cp);
                if (ap) ex.frame_wasm_free(ap);
            }
            if (!rh) throw new Error(lastError() || 'WASM document dispatch failed');
            const r = morphHelpers.reader(takeBytesHandle(rh));
            r.expectTag('FDS1');
            const ok = r.u8() !== 0, code = r.str(), message = r.str(), hasData = r.u8() !== 0, fvLen = r.u32();
            const data = hasData && fvLen && valuesCodec ? valuesCodec.decode(r.sub(fvLen)) : null;
            return { ok, code, message, data };
        },
        editorSessionHost(handle, op, opts = {}, valuesCodec = null) {
            return morphHelpers.editorSessionHost(ex, allocBytes, takeBytesHandle, handle, op, opts, valuesCodec);
        },
        editorSessionHistory(handle, op, opts = {}) {
            return morphHelpers.editorSessionHistory(ex, allocBytes, takeBytesHandle, handle, op, opts);
        },
        editorSessionBatch(handle, op, opts = {}, valuesCodec = null) {
            return morphHelpers.editorSessionBatch(ex, allocBytes, takeBytesHandle, handle, op, opts, valuesCodec);
        },
        fvEncode(flags, stream) {
            return morphHelpers.fvEncode(ex, allocBytes, takeBytesHandle, flags, stream);
        },
        fvDecode(wire) {
            return morphHelpers.fvDecode(ex, allocBytes, takeBytesHandle, wire);
        },
        fvStrings(wire) {
            return morphHelpers.fvStrings(ex, allocBytes, takeBytesHandle, wire);
        },
        plantFoliageShapes(presetIdx, dayOfYear, coniferShape, density, leafSlenderness, twigThickness) {
            return morphHelpers.plantFoliageShapes(ex, takeBytesHandle, presetIdx, dayOfYear, coniferShape, density, leafSlenderness, twigThickness);
        },
        plantGardenPng(presetIdx, dayOfYear, density) {
            return morphHelpers.plantGardenPng(ex, takeBytesHandle, presetIdx, dayOfYear, density);
        },
        parseMTL(text) {
            return morphHelpers.parseMTL(ex, allocBytes, takeBytesHandle, text);
        },
        writeIndexedMesh(op, vtk, payload) {
            return morphHelpers.writeIndexedMesh(ex, allocBytes, takeBytesHandle, op, vtk, payload);
        },

        authorLedger(words) {
            if (!Array.isArray(words)) return 'Invalid author ledger packet';
            for (const n of words) if (!Number.isInteger(n) || n < 0 || n > 0xffffffff) return 'Invalid author ledger count';
            const n = words.length;
            ensurePureAnimScratch(n * 4, 0, 0);
            const view = new Uint32Array(mem.buffer, paTextPtr, n);
            view.set(words);
            if (!ex.frame_wasm_author_ledger(paTextPtr, n)) return lastError() || 'Invalid author ledger';
            words[0] = view[0];
            words[1] = view[1];
            return '';
        },

        authorValidateText(kind, text) {
            if (typeof text !== 'string') return false;
            const kindMap = { forbidden: 0, hex32: 1, recordId: 2, recordIdStrict: 3, owner: 4, field: 5, name: 6 };
            const kCode = typeof kind === 'number' ? kind : (kindMap[kind] ?? -1);
            if (kCode < 0) return false;
            ensurePureAnimScratch(text.length * 3 + 8, 0, 0);
            const u8 = new Uint8Array(mem.buffer, paTextPtr, paTextCap);
            const { written } = textEncoder.encodeInto(text, u8);
            return ex.frame_wasm_author_validate_text(kCode >>> 0, paTextPtr, written >>> 0) === 1;
        },

        authorValidateCasEnvelope(curEpoch, expEpoch, curEnvRev, expEnvRev, activeCount, retiredCount) {
            return ex.frame_wasm_author_validate_cas(
                0, +curEpoch, +expEpoch, +curEnvRev, +expEnvRev, activeCount >>> 0, retiredCount >>> 0
            ) >>> 0;
        },

        authorValidateCasRecordStep(isNew, isRetired, sameContent, prevRev, nextRev) {
            const flags = (isNew ? 1 : 0) | (isRetired ? 2 : 0) | (sameContent ? 4 : 0);
            return ex.frame_wasm_author_validate_cas(1, +prevRev, +nextRev, 0, 0, flags >>> 0, 0) >>> 0;
        },

        validateFieldText(kind, text) {
            if (typeof text !== 'string') return false;
            const kindMap = { name: 0, field: 1, paramString: 2 };
            const kCode = typeof kind === 'number' ? kind : (kindMap[kind] ?? -1);
            if (kCode < 0) return false;
            if (text.length === 0) return ex.frame_wasm_field_validate_text_v1(kCode >>> 0, 0, 0) === 1;
            const byteLen = text.length * 2 + 4;
            ensurePureAnimScratch(byteLen, 0, 0);
            const u16 = new Uint16Array(mem.buffer, paTextPtr, text.length);
            for (let i = 0; i < text.length; i++) u16[i] = text.charCodeAt(i);
            return ex.frame_wasm_field_validate_text_v1(kCode >>> 0, paTextPtr, text.length >>> 0) === 1;
        },

        validateFieldNumber(flags, value, minimum, maximum) {
            if (typeof flags !== 'number' || (flags >>> 0) !== flags || typeof value !== 'number' ||
                typeof minimum !== 'number' || typeof maximum !== 'number') return 1;
            return ex.frame_wasm_field_validate_number_v1(flags, value, minimum, maximum) >>> 0;
        },

        preflightFieldWrites(rows) {
            const n = Array.isArray(rows) ? rows.length : 0;
            if (!n) return { status: 17, failedIndex: 0 };
            ensurePureAnimScratch(n * 32 + 16, 0, 0);
            const dv = new DataView(mem.buffer);
            const base = paTextPtr;
            const failPtr = paOutValPtr;
            for (let i = 0; i < n; i++) {
                const r = rows[i], o = base + i * 32;
                dv.setFloat64(o, +(r.numValue ?? 0), true);
                dv.setFloat64(o + 8, +(r.minVal ?? 0), true);
                dv.setFloat64(o + 16, +(r.maxVal ?? 0), true);
                dv.setUint32(o + 24, r.flags >>> 0, true);
                dv.setUint32(o + 28, r.valueKind >>> 0, true);
            }
            const status = ex.frame_wasm_field_write_preflight_v1(base, n >>> 0, failPtr) >>> 0;
            const failedIndex = dv.getUint32(failPtr, true) >>> 0;
            return { status, failedIndex };
        },

        nativeFieldOptions() {
            return readFrameFieldOptions(mem.buffer, ex.frame_wasm_field_native_options_v2());
        },

        creationCatalog() {
            if (cachedCreationCatalog) return cachedCreationCatalog;
            const h = ex.frame_wasm_creation_catalog_v1() >>> 0;
            if (!h) throw Error(lastErr() || 'Invalid creation catalog');
            try {
                const raw = new Uint8Array(mem.buffer, ex.frame_wasm_bytes_ptr(h) >>> 0, ex.frame_wasm_bytes_len(h) >>> 0);
                const dv = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                let o = 0;
                const count = dv.getUint32(o, true); o += 4;
                const list = new Array(count), byKey = new Map(), primitivePivotSet = new Set();
                for (let i = 0; i < count; i++) {
                    const typeId = raw[o], pivotPolicy = raw[o + 1]; o += 4;
                    const flags = dv.getUint32(o, true); o += 4;
                    const keyLen = dv.getUint16(o, true), nameLen = dv.getUint16(o + 2, true); o += 4;
                    const key = textDecoder.decode(raw.subarray(o, o + keyLen)); o += keyLen;
                    const defaultName = textDecoder.decode(raw.subarray(o, o + nameLen)); o += nameLen;
                    const pCount = dv.getUint32(o, true); o += 4;
                    const defs = {};
                    for (let j = 0; j < pCount; j++) {
                        const kind = raw[o], bVal = raw[o + 1], kLen = dv.getUint16(o + 2, true); o += 4;
                        const pKey = textDecoder.decode(raw.subarray(o, o + kLen)); o += kLen;
                        if (kind === 0) { defs[pKey] = dv.getFloat64(o, true); o += 8; }
                        else if (kind === 1) defs[pKey] = bVal !== 0;
                        else { const sLen = dv.getUint16(o, true); o += 2; defs[pKey] = textDecoder.decode(raw.subarray(o, o + sLen)); o += sLen; }
                    }
                    const entry = { typeId, key, defaultName, pivotPolicy, flags, defaults: defs };
                    list[i] = entry; byKey.set(key, entry);
                    if (pivotPolicy === 0) primitivePivotSet.add(key);
                }
                if (o !== raw.byteLength) throw Error('Malformed creation catalog');
                return (cachedCreationCatalog = { list, byKey, primitivePivotSet });
            } finally { ex.frame_wasm_bytes_free(h); }
        },

        clipboardCapture(objects, selectedHashes) {
            const list = objects || [], sel = Array.from(selectedHashes || []), n = list.length, s = sel.length, none = 0xffffffff;
            const bytes = 16 + n * 8 + s * 4;
            if (bytes > 0xffffffff) throw RangeError('Clipboard capture exceeds WASM memory');
            const index = new Map();
            for (let i = 0; i < n; i++) index.set(list[i].hash, i);
            const buf = new Uint8Array(bytes), dv = new DataView(buf.buffer);
            dv.setUint32(0, 0x50435043, true); dv.setUint32(4, 0, true); dv.setUint32(8, n >>> 0, true); dv.setUint32(12, s >>> 0, true);
            let off = 16;
            for (let i = 0; i < n; i++) {
                const p = list[i].parent;
                dv.setUint32(off, (p != null && index.has(p) ? index.get(p) : none) >>> 0, true);
                dv.setInt32(off + 4, i | 0, true);
                off += 8;
            }
            for (let i = 0; i < s; i++) {
                const slot = index.get(sel[i]);
                if (slot == null) return { status: 2, roots: [], authoredOrder: [], installOrder: [], flatRank: [], isRootMask: [] };
                dv.setUint32(off, slot >>> 0, true);
                off += 4;
            }
            const p = allocBytes(buf);
            try {
                const raw = takeBytesHandle(ex.frame_wasm_clipboard_capture_v1(p, bytes >>> 0));
                const rd = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                if (raw.byteLength < 16 || rd.getUint32(0, true) !== 0x4F435043) throw Error('Malformed clipboard capture response');
                const status = rd.getUint32(4, true), rc = rd.getUint32(8, true), mc = rd.getUint32(12, true);
                if (raw.byteLength !== 16 + rc * 4 + mc * 13) throw Error('Malformed clipboard capture response');
                let ro = 16;
                const roots = new Array(rc), authoredOrder = new Array(mc), installOrder = new Array(mc), flatRank = new Array(mc), isRootMask = new Array(mc);
                for (let i = 0; i < rc; i++) { roots[i] = rd.getUint32(ro, true); ro += 4; }
                for (let i = 0; i < mc; i++) { authoredOrder[i] = rd.getUint32(ro, true); ro += 4; }
                for (let i = 0; i < mc; i++) { installOrder[i] = rd.getUint32(ro, true); ro += 4; }
                for (let i = 0; i < mc; i++) { flatRank[i] = rd.getUint32(ro, true); ro += 4; }
                for (let i = 0; i < mc; i++) isRootMask[i] = raw[ro++];
                return { status, roots, authoredOrder, installOrder, flatRank, isRootMask };
            } finally { ex.frame_wasm_free(p); }
        },

        planCopy(mode, objects, requestedHashes, destination = null, opts = null) {
            const none = 0xffffffff, list = objects || [], reqs = Array.from(requestedHashes || []), n = list.length;
            const modeNum = mode === 'drop' ? 1 : 0;
            const index = new Map();
            for (let i = 0; i < n; i++) index.set(list[i].hash, i);
            let targetSlot = none, zone = 0;
            if (modeNum === 1) {
                const target = destination?.target;
                zone = target == null ? 2 : ({ before: -1, child: 0, after: 1 })[destination?.mode];
                if (!Number.isInteger(zone)) return { status: 3, members: [], authoredMembers: [], selectedMemberIdx: [], resolvedRefs: [], cut: 0, unitePasteParent: none, uniteParentFellBack: false, primaryMemberIdx: none };
                if (target != null) {
                    const slot = index.get(target);
                    if (slot == null) return { status: 3, members: [], authoredMembers: [], selectedMemberIdx: [], resolvedRefs: [], cut: 0, unitePasteParent: none, uniteParentFellBack: false, primaryMemberIdx: none };
                    targetSlot = slot;
                }
            }
            const reqSlots = new Array(reqs.length);
            for (let i = 0; i < reqs.length; i++) {
                const slot = index.get(reqs[i]);
                if (slot == null) return { status: 2, members: [], authoredMembers: [], selectedMemberIdx: [], resolvedRefs: [], cut: 0, unitePasteParent: none, uniteParentFellBack: false, primaryMemberIdx: none };
                reqSlots[i] = slot;
            }
            const isHex = s => typeof s === 'string' && s.length === 32 && /^[0-9a-f]{32}$/i.test(s);
            const wrHex = (u8, o, s) => { if (!isHex(s)) { u8.fill(0, o, o + 16); return; } for (let k = 0; k < 16; k++) u8[o + k] = parseInt(s.slice(k * 2, k * 2 + 2), 16); };
            const rdHex = (u8, o) => { let z = 0; for (let k = 0; k < 16; k++) z |= u8[o + k]; if (!z) return null; let s = ''; for (let k = 0; k < 16; k++) s += u8[o + k].toString(16).padStart(2, '0'); return s; };
            const kindOf = o => { const t = o?.spline?.type || o?.type; return t === 'render' ? 1 : t === 'cloner' ? 2 : t === 'unite' ? 3 : t === 'target' ? 4 : t === 'instance' ? 5 : 0; };
            const refs = [];
            for (let i = 0; i < n; i++) {
                const o = list[i], t = o?.spline?.type, ref = o?.spline?.params?.object;
                if (isHex(ref)) {
                    if (t === 'instance') refs.push([i, 0, ref]);
                    else if (t === 'target') refs.push([i, 1, ref]);
                    else if (t === 'cloner') refs.push([i, o.spline.params?.type === 'object' ? 2 : 3, ref]);
                }
                for (const tag of o?.authoring?.tags || []) if (tag?.kind === 'physics' && Array.isArray(tag.colliders)) for (const c of tag.colliders) if (isHex(c)) refs.push([i, 4, c]);
            }
            const fresh = opts?.freshGuids || [];
            const bytes = 32 + n * 128 + refs.length * 24 + fresh.length * 16 + reqSlots.length * 4;
            if (bytes > 0xffffffff) throw RangeError('Copy plan exceeds WASM memory');
            const buf = new Uint8Array(bytes), dv = new DataView(buf.buffer);
            const id12 = [1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0], resolveWorld = opts?.resolveWorld;
            dv.setUint32(0, 0x4C505043, true); dv.setUint32(4, modeNum, true); dv.setUint32(8, n >>> 0, true); dv.setUint32(12, refs.length >>> 0, true);
            dv.setUint32(16, reqSlots.length >>> 0, true); dv.setUint32(20, targetSlot >>> 0, true); dv.setInt32(24, zone | 0, true); dv.setUint32(28, fresh.length >>> 0, true);
            let off = 32;
            for (let i = 0; i < n; i++) {
                const o = list[i], rw = resolveWorld ? resolveWorld(o, i) : null;
                wrHex(buf, off, o.hash);
                const p = o.parent != null && index.has(o.parent) ? index.get(o.parent) : none;
                dv.setUint32(off + 16, p >>> 0, true); dv.setInt32(off + 20, i | 0, true);
                buf[off + 24] = kindOf(o); buf[off + 25] = (o.flags ?? 3) & 7; buf[off + 26] = rw?.resolvedWorld ? 1 : 0;
                const m = (rw?.local && rw.local.length === 12) ? rw.local : (o.matrix && o.matrix.length === 12 ? o.matrix : id12);
                for (let k = 0; k < 12; k++) dv.setFloat64(off + 32 + k * 8, m[k], true);
                off += 128;
            }
            for (const [slot, rk, tgt] of refs) { dv.setUint32(off, slot >>> 0, true); dv.setUint32(off + 4, rk >>> 0, true); wrHex(buf, off + 8, tgt); off += 24; }
            for (const g of fresh) { wrHex(buf, off, g); off += 16; }
            for (const s of reqSlots) { dv.setUint32(off, s >>> 0, true); off += 4; }
            const ptr = allocBytes(buf);
            try {
                const raw = takeBytesHandle(ex.frame_wasm_copy_plan_v1(ptr, bytes >>> 0));
                const rd = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                if (raw.byteLength < 40 || rd.getUint32(0, true) !== 0x4F505043) throw Error('Malformed copy plan response');
                const status = rd.getUint32(4, true), cut = rd.getUint32(8, true), unitePasteParent = rd.getUint32(12, true),
                    pFlags = rd.getUint32(16, true), mc = rd.getUint32(20, true), rc = rd.getUint32(24, true), sc = rd.getUint32(28, true), primaryMemberIdx = rd.getUint32(32, true);
                if (raw.byteLength !== 40 + mc * 164 + sc * 4 + rc * 24) throw Error('Malformed copy plan response');
                let ro = 40;
                const members = new Array(mc);
                for (let i = 0; i < mc; i++) {
                    const sourceSlot = rd.getUint32(ro, true), authoredRank = rd.getUint32(ro + 4, true), rootOrdinal = rd.getUint32(ro + 8, true),
                        destFlags = raw[ro + 12], overrideLocal = raw[ro + 13] !== 0,
                        sourceGuid = rdHex(raw, ro + 16), destGuid = rdHex(raw, ro + 32), destParent = rdHex(raw, ro + 48), destLocal = new Float64Array(12);
                    for (let k = 0; k < 12; k++) destLocal[k] = rd.getFloat64(ro + 64 + k * 8, true);
                    members[i] = { sourceSlot, authoredRank, rootOrdinal, destFlags, overrideLocal, sourceGuid, destGuid, destParent, destLocal };
                    ro += 160;
                }
                const authoredMembers = new Array(mc), selectedMemberIdx = new Array(sc), resolvedRefs = new Array(rc);
                for (let i = 0; i < mc; i++) { authoredMembers[i] = rd.getUint32(ro, true); ro += 4; }
                for (let i = 0; i < sc; i++) { selectedMemberIdx[i] = rd.getUint32(ro, true); ro += 4; }
                for (let i = 0; i < rc; i++) { resolvedRefs[i] = { refIndex: rd.getUint32(ro, true), resolution: rd.getUint32(ro + 4, true), destTarget: rdHex(raw, ro + 8) }; ro += 24; }
                return { status, cut, unitePasteParent, uniteParentFellBack: (pFlags & 1) !== 0, members, authoredMembers, selectedMemberIdx, primaryMemberIdx, resolvedRefs };
            } finally { ex.frame_wasm_free(ptr); }
        },

        planPaste(destObjects, destSelectedHashes, clipObjects, opts = null) {
            const none = 0xffffffff, dList = destObjects || [], cList = clipObjects || [], dn = dList.length, cn = cList.length;
            const dIndex = new Map(), cIndex = new Map();
            for (let i = 0; i < dn; i++) dIndex.set(dList[i].hash, i);
            for (let i = 0; i < cn; i++) cIndex.set(cList[i].hash, i);
            const dSel = [];
            for (const h of destSelectedHashes || []) { const slot = dIndex.get(h); if (slot != null) dSel.push(slot); }
            const isHex = s => typeof s === 'string' && s.length === 32 && /^[0-9a-f]{32}$/i.test(s);
            const wrHex = (u8, o, s) => { if (!isHex(s)) { u8.fill(0, o, o + 16); return; } for (let k = 0; k < 16; k++) u8[o + k] = parseInt(s.slice(k * 2, k * 2 + 2), 16); };
            const rdHex = (u8, o) => { let z = 0; for (let k = 0; k < 16; k++) z |= u8[o + k]; if (!z) return null; let s = ''; for (let k = 0; k < 16; k++) s += u8[o + k].toString(16).padStart(2, '0'); return s; };
            const kindOf = o => { const t = o?.spline?.type || o?.type; return t === 'render' ? 1 : t === 'cloner' ? 2 : t === 'unite' ? 3 : t === 'target' ? 4 : t === 'instance' ? 5 : 0; };
            const collectRefs = list => {
                const out = [];
                for (let i = 0; i < list.length; i++) {
                    const o = list[i], t = o?.spline?.type, ref = o?.spline?.params?.object;
                    if (isHex(ref)) {
                        if (t === 'instance') out.push([i, 0, ref]);
                        else if (t === 'target') out.push([i, 1, ref]);
                        else if (t === 'cloner') out.push([i, o.spline.params?.type === 'object' ? 2 : 3, ref]);
                    }
                    for (const tag of o?.authoring?.tags || []) if (tag?.kind === 'physics' && Array.isArray(tag.colliders)) for (const c of tag.colliders) if (isHex(c)) out.push([i, 4, c]);
                }
                return out;
            };
            const dRefs = collectRefs(dList), cRefs = collectRefs(cList), fresh = opts?.freshGuids || [];
            const uWorld = opts?.uniteParentWorldMm && opts.uniteParentWorldMm.length === 12 ? opts.uniteParentWorldMm : null;
            const bytes = 32 + (uWorld ? 96 : 0) + dn * 128 + dRefs.length * 24 + cn * 128 + cRefs.length * 24 + fresh.length * 16 + dSel.length * 4;
            if (bytes > 0xffffffff) throw RangeError('Paste plan exceeds WASM memory');
            const buf = new Uint8Array(bytes), dv = new DataView(buf.buffer), id12 = [1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0];
            dv.setUint32(0, 0x53505043, true); dv.setUint32(4, uWorld ? 1 : 0, true); dv.setUint32(8, dn >>> 0, true); dv.setUint32(12, dRefs.length >>> 0, true);
            dv.setUint32(16, dSel.length >>> 0, true); dv.setUint32(20, cn >>> 0, true); dv.setUint32(24, cRefs.length >>> 0, true); dv.setUint32(28, fresh.length >>> 0, true);
            let off = 32;
            if (uWorld) { for (let k = 0; k < 12; k++) dv.setFloat64(off + k * 8, uWorld[k], true); off += 96; }
            const writeNodes = (list, idxMap) => {
                for (let i = 0; i < list.length; i++) {
                    const o = list[i];
                    wrHex(buf, off, o.hash);
                    const p = o.parent != null && idxMap.has(o.parent) ? idxMap.get(o.parent) : none;
                    dv.setUint32(off + 16, p >>> 0, true); dv.setInt32(off + 20, i | 0, true);
                    buf[off + 24] = kindOf(o); buf[off + 25] = (o.flags ?? 3) & 7; buf[off + 26] = 0;
                    const m = o.matrix && o.matrix.length === 12 ? o.matrix : id12;
                    for (let k = 0; k < 12; k++) dv.setFloat64(off + 32 + k * 8, m[k], true);
                    off += 128;
                }
            };
            writeNodes(dList, dIndex);
            for (const [slot, rk, tgt] of dRefs) { dv.setUint32(off, slot >>> 0, true); dv.setUint32(off + 4, rk >>> 0, true); wrHex(buf, off + 8, tgt); off += 24; }
            writeNodes(cList, cIndex);
            for (const [slot, rk, tgt] of cRefs) { dv.setUint32(off, slot >>> 0, true); dv.setUint32(off + 4, rk >>> 0, true); wrHex(buf, off + 8, tgt); off += 24; }
            for (const g of fresh) { wrHex(buf, off, g); off += 16; }
            for (const s of dSel) { dv.setUint32(off, s >>> 0, true); off += 4; }
            const ptr = allocBytes(buf);
            try {
                const raw = takeBytesHandle(ex.frame_wasm_paste_plan_v1(ptr, bytes >>> 0));
                const rd = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
                if (raw.byteLength < 40 || rd.getUint32(0, true) !== 0x4F505043) throw Error('Malformed paste plan response');
                const status = rd.getUint32(4, true), cut = rd.getUint32(8, true), unitePasteParent = rd.getUint32(12, true),
                    pFlags = rd.getUint32(16, true), mc = rd.getUint32(20, true), rc = rd.getUint32(24, true), sc = rd.getUint32(28, true), primaryMemberIdx = rd.getUint32(32, true);
                if (raw.byteLength !== 40 + mc * 164 + sc * 4 + rc * 24) throw Error('Malformed paste plan response');
                let ro = 40;
                const members = new Array(mc);
                for (let i = 0; i < mc; i++) {
                    const sourceSlot = rd.getUint32(ro, true), authoredRank = rd.getUint32(ro + 4, true), rootOrdinal = rd.getUint32(ro + 8, true),
                        destFlags = raw[ro + 12], overrideLocal = raw[ro + 13] !== 0,
                        sourceGuid = rdHex(raw, ro + 16), destGuid = rdHex(raw, ro + 32), destParent = rdHex(raw, ro + 48), destLocal = new Float64Array(12);
                    for (let k = 0; k < 12; k++) destLocal[k] = rd.getFloat64(ro + 64 + k * 8, true);
                    members[i] = { sourceSlot, authoredRank, rootOrdinal, destFlags, overrideLocal, sourceGuid, destGuid, destParent, destLocal };
                    ro += 160;
                }
                const authoredMembers = new Array(mc), selectedMemberIdx = new Array(sc), resolvedRefs = new Array(rc);
                for (let i = 0; i < mc; i++) { authoredMembers[i] = rd.getUint32(ro, true); ro += 4; }
                for (let i = 0; i < sc; i++) { selectedMemberIdx[i] = rd.getUint32(ro, true); ro += 4; }
                for (let i = 0; i < rc; i++) { resolvedRefs[i] = { refIndex: rd.getUint32(ro, true), resolution: rd.getUint32(ro + 4, true), destTarget: rdHex(raw, ro + 8) }; ro += 24; }
                return { status, cut, unitePasteParent, uniteParentFellBack: (pFlags & 1) !== 0, members, authoredMembers, selectedMemberIdx, primaryMemberIdx, resolvedRefs };
            } finally { ex.frame_wasm_free(ptr); }
        },

        authorValidate(mode, bytes) {
            const u8 = ArrayBuffer.isView(bytes) ? new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength) : new Uint8Array(bytes);
            ensurePureAnimScratch(u8.byteLength + 16, 0, 0);
            if (u8.byteLength) new Uint8Array(mem.buffer, paTextPtr, u8.byteLength).set(u8);
            const ok = ex.frame_wasm_author_validate_v1(mode >>> 0, u8.byteLength ? paTextPtr : 0, u8.byteLength >>> 0) === 1;
            return ok ? '' : (lastError() || 'Invalid author data');
        },

        authorTransform(mode, bytes) {
            const u8 = ArrayBuffer.isView(bytes) ? new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength) : new Uint8Array(bytes);
            ensurePureAnimScratch(u8.byteLength + 16, 0, 0);
            if (u8.byteLength) new Uint8Array(mem.buffer, paTextPtr, u8.byteLength).set(u8);
            const h = ex.frame_wasm_author_transform_v1(mode >>> 0, u8.byteLength ? paTextPtr : 0, u8.byteLength >>> 0) >>> 0;
            if (!h) throw new Error(lastError() || 'authorTransform failed');
            return takeBytesHandle(h);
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

    function readOutlineStats(bytes, dv, offRef) {
        const rd64 = () => { const v = dv.getFloat64(offRef.o, true); offRef.o += 8; return v; };
        const rd32 = () => { const v = dv.getUint32(offRef.o, true); offRef.o += 4; return v; };
        const rdStr = () => {
            const n = rd32();
            const s = n ? textDecoder.decode(bytes.subarray(offRef.o, offRef.o + n)) : '';
            offRef.o += n;
            return s;
        };
        const out = {
            disjointGroups: rd64(),
            inputEdges: rd64(),
            pairTests: rd64(),
            crossings: rd64(),
            fitCompactions: rd32(),
            fitRefinements: rd32(),
            inwardHandleShrinks: rd32(),
            sourceMergeTolerance: rd64(),
            backend: rdStr(),
            inputCurves: rd32(),
            outputCurves: rd32(),
            outputContours: rd32(),
            fitTolerance: rd64(),
            sampleTolerance: rd64(),
            milliseconds: rd64(),
        };
        const method = rdStr();
        const refined = rd32();
        const snapped = rd32();
        const probeErr = rd64();
        const rej = rd32();
        if (method) {
            out.fixedCubicMethod = method;
            out.fixedCubicRefined = refined;
            out.fixedCubicSnapped = snapped;
            out.fixedCubicProbeError = probeErr;
            out.fixedCubicRejectedContours = rej;
        }
        return out;
    }

    function packCft1(p0, p3, tanA, tanB, samples, options) {
        const dim = p0.length === 3 ? 3 : 2;
        const seed = options?.seed || null;
        const iters = options?.iterations ?? 6;
        const sampleCount = samples.length;
        const size = 4 + 2 + 4 + (4 * dim + (seed ? 2 : 0)) * 8 + 4 + sampleCount * (dim + 2) * 8;
        const buf = new Uint8Array(size);
        const dv = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x43; buf[o++] = 0x46; buf[o++] = 0x54; buf[o++] = 0x31; // "CFT1"
        buf[o++] = dim;
        buf[o++] = seed ? 1 : 0;
        dv.setInt32(o, iters, true); o += 4;
        const wVec = (v) => { for (let k = 0; k < dim; k++) { dv.setFloat64(o, v[k], true); o += 8; } };
        wVec(p0); wVec(p3); wVec(tanA); wVec(tanB);
        if (seed) { dv.setFloat64(o, seed[0], true); o += 8; dv.setFloat64(o, seed[1], true); o += 8; }
        dv.setUint32(o, sampleCount, true); o += 4;
        for (let i = 0; i < sampleCount; i++) {
            const q = samples[i];
            wVec(q.p);
            dv.setFloat64(o, q.t, true); o += 8;
            dv.setFloat64(o, q.w ?? 1, true); o += 8;
        }
        return buf;
    }

    function unpackCfo1(bytes) {
        const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 5 || dv.getUint32(0, true) !== 0x314f4643) {
            throw new Error('Invalid CFO1 cubic fit response');
        }
        let o = 4;
        const dim = bytes[o++];
        const cp = new Array(4);
        for (let k = 0; k < 4; k++) {
            const pt = new Array(dim);
            for (let d = 0; d < dim; d++) { pt[d] = dv.getFloat64(o, true); o += 8; }
            cp[k] = pt;
        }
        const lengths = [dv.getFloat64(o, true), dv.getFloat64(o + 8, true)]; o += 16;
        const maxError = dv.getFloat64(o, true); o += 8;
        const rmsError = dv.getFloat64(o, true); o += 8;
        return { cp, lengths, maxError, rmsError };
    }

    function packOlp1(paths, fitTol) {
        const encPaths = paths.map((p) => ({
            closed: !!p.closed,
            curves: p.curves.map((c) => ({
                id: textEncoder.encode(String(c.id ?? '')),
                cp: c.cp,
                soft: !!c.soft,
            })),
        }));
        let size = 4 + 8 + 4;
        for (const p of encPaths) {
            size += 1 + 4;
            for (const c of p.curves) size += 4 + c.id.byteLength + 64 + 1;
        }
        const buf = new Uint8Array(size);
        const dv = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x4f; buf[o++] = 0x4c; buf[o++] = 0x50; buf[o++] = 0x31; // "OLP1"
        dv.setFloat64(o, Number.isFinite(+fitTol) && fitTol !== null ? +fitTol : -1, true); o += 8;
        dv.setUint32(o, encPaths.length, true); o += 4;
        for (const p of encPaths) {
            buf[o++] = p.closed ? 1 : 0;
            dv.setUint32(o, p.curves.length, true); o += 4;
            for (const c of p.curves) {
                dv.setUint32(o, c.id.byteLength, true); o += 4;
                buf.set(c.id, o); o += c.id.byteLength;
                for (let k = 0; k < 4; k++) {
                    dv.setFloat64(o, c.cp[k][0], true); o += 8;
                    dv.setFloat64(o, c.cp[k][1], true); o += 8;
                }
                buf[o++] = c.soft ? 1 : 0;
            }
        }
        return buf;
    }

    function unpackOlo1(bytes, paths, fitTol) {
        const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 44 || dv.getUint32(0, true) !== 0x314f4c4f) {
            throw new Error('Invalid OLO1 outline prepare response');
        }
        const ref = { o: 4 };
        const handle = dv.getUint32(ref.o, true); ref.o += 4;
        const scale = dv.getFloat64(ref.o, true); ref.o += 8;
        const ox = dv.getFloat64(ref.o, true); ref.o += 8;
        const oy = dv.getFloat64(ref.o, true); ref.o += 8;
        const tol = dv.getFloat64(ref.o, true); ref.o += 8;
        const sampleTolerance = dv.getFloat64(ref.o, true); ref.o += 8;
        const stats = readOutlineStats(bytes, dv, ref);
        const origin = [ox, oy];
        return {
            _handle: handle,
            _paths: paths,
            _fitTol: fitTol,
            scale,
            origin,
            tol,
            sampleTolerance,
            stats,
            toLocal: (p) => [(p[0] - ox) / scale, (p[1] - oy) / scale],
            toWorld: (p) => [ox + p[0] * scale, oy + p[1] * scale],
        };
    }

    function unpackOlr1(bytes) {
        const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 8 || dv.getUint32(0, true) !== 0x31524c4f) {
            throw new Error('Invalid OLR1 outline offset response');
        }
        const ref = { o: 4 };
        const rd32 = () => { const v = dv.getUint32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = dv.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => {
            const n = rd32();
            const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : '';
            ref.o += n;
            return s;
        };
        const loopCount = rd32();
        const loops = new Array(loopCount);
        for (let i = 0; i < loopCount; i++) {
            const area = rd64();
            const pieceCount = rd32();
            const pieces = new Array(pieceCount);
            for (let j = 0; j < pieceCount; j++) {
                const fl = bytes[ref.o++];
                const cp = [[rd64(), rd64()], [rd64(), rd64()], [rd64(), rd64()], [rd64(), rd64()]];
                const localCp = [[rd64(), rd64()], [rd64(), rd64()], [rd64(), rd64()], [rd64(), rd64()]];
                const ptCount = rd32();
                const points = new Array(ptCount);
                for (let k = 0; k < ptCount; k++) points[k] = [rd64(), rd64()];
                const source = rdStr();
                const kind = rdStr();
                const pc = { cp, localCp, points, straight: (fl & 1) !== 0, source, kind };
                if (fl & 2) pc.sourceRange = [rd64(), rd64()];
                if (fl & 4) pc.topologyTrimmed = true;
                pieces[j] = pc;
            }
            const polyCount = rd32();
            const polyline = new Array(polyCount);
            for (let k = 0; k < polyCount; k++) polyline[k] = [rd64(), rd64()];
            loops[i] = { pieces, area, polyline };
        }
        const stats = readOutlineStats(bytes, dv, ref);
        return { loops, stats };
    }

    function packOla1(paths, rule) {
        const ruleCode = rule === 'evenodd' ? 1 : rule === 'nonzero' ? 2 : 0;
        const enc = paths.map((p) => {
            const trs = Array.isArray(p.traces) ? p.traces.map((tr) => {
                if (!tr) return null;
                return {
                    id: textEncoder.encode(String(tr.id ?? '')),
                    kind: textEncoder.encode(String(tr.kind ?? '')),
                    t0: tr.t0 ?? 0,
                    t1: tr.t1 ?? 1,
                    source: textEncoder.encode(String(tr.source ?? '')),
                };
            }) : [];
            return { closed: p.closed !== false, p: p.p || [], traces: trs };
        });
        let size = 4 + 1 + 4;
        for (const p of enc) {
            size += 1 + 4 + p.p.length * 16 + 4;
            for (const tr of p.traces) {
                size += 1;
                if (tr) size += 4 + tr.id.byteLength + 4 + tr.kind.byteLength + 16 + 4 + tr.source.byteLength;
            }
        }
        const buf = new Uint8Array(size);
        const dv = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x4f; buf[o++] = 0x4c; buf[o++] = 0x41; buf[o++] = 0x31; // "OLA1"
        buf[o++] = ruleCode;
        dv.setUint32(o, enc.length, true); o += 4;
        for (const p of enc) {
            buf[o++] = p.closed ? 1 : 0;
            dv.setUint32(o, p.p.length, true); o += 4;
            for (let j = 0; j < p.p.length; j++) {
                dv.setFloat64(o, p.p[j][0], true); o += 8;
                dv.setFloat64(o, p.p[j][1], true); o += 8;
            }
            dv.setUint32(o, p.traces.length, true); o += 4;
            for (const tr of p.traces) {
                if (!tr) { buf[o++] = 0; continue; }
                buf[o++] = 1;
                dv.setUint32(o, tr.id.byteLength, true); o += 4; buf.set(tr.id, o); o += tr.id.byteLength;
                dv.setUint32(o, tr.kind.byteLength, true); o += 4; buf.set(tr.kind, o); o += tr.kind.byteLength;
                dv.setFloat64(o, tr.t0, true); o += 8;
                dv.setFloat64(o, tr.t1, true); o += 8;
                dv.setUint32(o, tr.source.byteLength, true); o += 4; buf.set(tr.source, o); o += tr.source.byteLength;
            }
        }
        return buf;
    }

    function unpackOlp2(bytes, statsOut) {
        const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 8 || dv.getUint32(0, true) !== 0x32504c4f) {
            throw new Error('Invalid OLP2 outline arrangement response');
        }
        const ref = { o: 4 };
        const rd32 = () => { const v = dv.getUint32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = dv.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => {
            const n = rd32();
            const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : '';
            ref.o += n;
            return s;
        };
        const count = rd32();
        const loops = new Array(count);
        for (let i = 0; i < count; i++) {
            const closed = bytes[ref.o++] !== 0;
            const pc = rd32();
            const p = new Array(pc);
            for (let j = 0; j < pc; j++) p[j] = [rd64(), rd64()];
            const tc = rd32();
            const traces = new Array(tc);
            for (let j = 0; j < tc; j++) {
                if (!bytes[ref.o++]) { traces[j] = null; continue; }
                const idRaw = rdStr();
                const kind = rdStr();
                const t0 = rd64();
                const t1 = rd64();
                const source = rdStr();
                const id = /^\d+$/.test(idRaw) ? Number(idRaw) : idRaw;
                const tr = { id, kind, t0, t1 };
                if (source) tr.source = source;
                traces[j] = tr;
            }
            loops[i] = { p, traces, closed };
        }
        const st = readOutlineStats(bytes, dv, ref);
        if (statsOut) {
            statsOut.disjointGroups = st.disjointGroups;
            statsOut.inputEdges = st.inputEdges;
            statsOut.pairTests = st.pairTests;
            statsOut.crossings = st.crossings;
        }
        return loops;
    }

    function encodeCageRecord(data) {
        const vEntries = Object.entries(data?.vertices || {});
        const sEntries = Object.entries(data?.segments || {});
        const seqs = Array.isArray(data?.sequences) ? data.sequences : [];
        const fhEntries = Object.entries(data?.freeHandles || {});
        const vIdx = new Map();
        const sIdx = new Map();
        const vIds = vEntries.map(([id], i) => { vIdx.set(id, i); return textEncoder.encode(id); });
        const sIds = sEntries.map(([id], i) => { sIdx.set(id, i); return textEncoder.encode(id); });
        const sSeqs = sEntries.map(([, s]) => textEncoder.encode(s?.sequence || ''));
        const qIds = seqs.map((q) => textEncoder.encode(q?.id || ''));
        const fhList = [];
        for (const [vid, fh] of fhEntries) {
            if (vIdx.has(vid) && fh && Array.isArray(fh.in) && Array.isArray(fh.out)) {
                fhList.push([vIdx.get(vid), fh.in, fh.out]);
            }
        }
        let size = 4 + 4 + 8 + 4;
        for (let i = 0; i < vEntries.length; i++) size += 4 + vIds[i].byteLength + 24;
        size += 4;
        for (let i = 0; i < sEntries.length; i++) {
            const ang = sEntries[i][1]?.approximation?.angle;
            const hasA = Number.isFinite(+ang) && +ang !== 0;
            size += 4 + sIds[i].byteLength + 8 + 1 + (hasA ? 8 : 0) + 48 + 4 + sSeqs[i].byteLength;
        }
        size += 4;
        for (let i = 0; i < seqs.length; i++) {
            const qSegs = Array.isArray(seqs[i]?.segments) ? seqs[i].segments : [];
            size += 4 + qIds[i].byteLength + 1 + 4 + 4 + qSegs.length * 4;
        }
        size += 4 + fhList.length * (4 + 48);
        return { vEntries, sEntries, seqs, vIdx, sIdx, vIds, sIds, sSeqs, qIds, fhList, size };
    }

    function writeCageRecord(buf, dv, o, rec) {
        const writeStr = (b) => { dv.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; };
        const write3 = (v) => {
            dv.setFloat64(o, +v[0], true); o += 8;
            dv.setFloat64(o, +v[1], true); o += 8;
            dv.setFloat64(o, +v[2], true); o += 8;
        };
        const approx = Number.isFinite(+rec.approxAngle) && +rec.approxAngle !== 0 ? +rec.approxAngle : 10;
        dv.setUint32(o, rec.version || 4, true); o += 4;
        dv.setUint32(o, rec.nextId || 1, true); o += 4;
        dv.setFloat64(o, approx, true); o += 8;
        dv.setUint32(o, rec.vEntries.length, true); o += 4;
        for (let i = 0; i < rec.vEntries.length; i++) {
            writeStr(rec.vIds[i]);
            write3(rec.vEntries[i][1]);
        }
        dv.setUint32(o, rec.sEntries.length, true); o += 4;
        for (let i = 0; i < rec.sEntries.length; i++) {
            const s = rec.sEntries[i][1] || {};
            writeStr(rec.sIds[i]);
            dv.setUint32(o, rec.vIdx.has(s.a) ? rec.vIdx.get(s.a) : 0xffffffff, true); o += 4;
            dv.setUint32(o, rec.vIdx.has(s.b) ? rec.vIdx.get(s.b) : 0xffffffff, true); o += 4;
            const ang = s.approximation?.angle;
            const hasA = Number.isFinite(+ang) && +ang !== 0;
            const fl = (s.soft !== undefined ? 1 : 0) | (s.soft ? 2 : 0) | (s.boundary !== undefined ? 4 : 0) | (s.boundary ? 8 : 0) | (hasA ? 16 : 0);
            buf[o++] = fl;
            if (hasA) { dv.setFloat64(o, +ang, true); o += 8; }
            write3(s.ha || [0, 0, 0]);
            write3(s.hb || [0, 0, 0]);
            writeStr(rec.sSeqs[i]);
        }
        dv.setUint32(o, rec.seqs.length, true); o += 4;
        for (let i = 0; i < rec.seqs.length; i++) {
            const q = rec.seqs[i] || {};
            writeStr(rec.qIds[i]);
            buf[o++] = q.closed ? 1 : 0;
            dv.setUint32(o, q.first != null && rec.vIdx.has(q.first) ? rec.vIdx.get(q.first) : 0xffffffff, true); o += 4;
            const qSegs = Array.isArray(q.segments) ? q.segments : [];
            dv.setUint32(o, qSegs.length, true); o += 4;
            for (let j = 0; j < qSegs.length; j++) {
                dv.setUint32(o, rec.sIdx.has(qSegs[j]) ? rec.sIdx.get(qSegs[j]) : 0xffffffff, true); o += 4;
            }
        }
        dv.setUint32(o, rec.fhList.length, true); o += 4;
        for (const [vi, fin, fout] of rec.fhList) {
            dv.setUint32(o, vi, true); o += 4;
            write3(fin);
            write3(fout);
        }
        return o;
    }

    function readCageRecord(bytes, dv, ref) {
        const rd32 = () => { const v = dv.getUint32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = dv.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => {
            const n = rd32();
            const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : '';
            ref.o += n;
            return s;
        };
        const version = rd32();
        const next = rd32();
        const angle = rd64();
        const vCount = rd32();
        const vIds = new Array(vCount);
        const vertices = {};
        for (let i = 0; i < vCount; i++) {
            const id = rdStr();
            vIds[i] = id;
            vertices[id] = [rd64(), rd64(), rd64()];
        }
        const sCount = rd32();
        const sIds = new Array(sCount);
        const segments = {};
        for (let i = 0; i < sCount; i++) {
            const id = rdStr();
            const a = rd32();
            const b = rd32();
            const fl = bytes[ref.o++];
            const segApprox = (fl & 16) ? rd64() : null;
            const ha = [rd64(), rd64(), rd64()];
            const hb = [rd64(), rd64(), rd64()];
            const sequence = rdStr();
            const seg = { id, a: vIds[a], b: vIds[b], ha, hb, sequence };
            if (segApprox !== null) seg.approximation = { angle: segApprox };
            if (fl & 1) seg.soft = (fl & 2) !== 0;
            if (fl & 4) seg.boundary = (fl & 8) !== 0;
            sIds[i] = id;
            segments[id] = seg;
        }
        const qCount = rd32();
        const sequences = new Array(qCount);
        for (let i = 0; i < qCount; i++) {
            const id = rdStr();
            const closed = bytes[ref.o++] !== 0;
            const first = rd32();
            const segLen = rd32();
            const segs = new Array(segLen);
            for (let j = 0; j < segLen; j++) segs[j] = sIds[rd32()];
            sequences[i] = { id, segments: segs, closed, first: first === 0xffffffff ? null : vIds[first] };
        }
        const fhCount = rd32();
        const freeHandles = {};
        for (let i = 0; i < fhCount; i++) {
            const vi = rd32();
            freeHandles[vIds[vi]] = { in: [rd64(), rd64(), rd64()], out: [rd64(), rd64(), rd64()] };
        }
        return { cage: { version, approximation: { angle }, next, vertices, segments, sequences, freeHandles }, sIds };
    }

    function packSgi1(type, inputs, params, axis, direct, mode) {
        const kind = type === 'spline_patch' ? 0 : type === 'extrude' ? 1 : type === 'lathe' ? 2 : type === 'sweep' ? 3 : -1;
        if (kind < 0) throw new Error('Unsupported generator type: ' + type);
        const startCap = params['start cap'] !== false;
        const endCap = params['end cap'] !== false;
        const hasAxis = kind === 2 && axis && axis.length === 16;
        const flags = (direct ? 1 : 0) | (startCap ? 2 : 0) | (endCap ? 4 : 0) |
            (params['start fillet type'] === 'round' ? 8 : 0) |
            (params['end fillet type'] === 'round' ? 16 : 0) |
            (hasAxis ? 32 : 0) |
            (params.movement === 'parallel' ? 64 : 0);
        const recs = (inputs || []).map((c) => {
            const rec = encodeCageRecord(c);
            rec.version = c?.version || 4;
            rec.nextId = c?.next || c?.nextId || 1;
            rec.approxAngle = c?.approximation?.angle;
            return rec;
        });
        let size = 4 + 4 + 32 + (hasAxis ? 128 : 0) + 4;
        for (const r of recs) size += r.size;
        const buf = new Uint8Array(size);
        const dv = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x47; buf[o++] = 0x49; buf[o++] = 0x31; // "SGI1"
        buf[o++] = mode & 0xff;
        buf[o++] = kind & 0xff;
        buf[o++] = flags & 0xff;
        buf[o++] = 0;
        dv.setFloat64(o, +params.offset || 0, true); o += 8;
        dv.setFloat64(o, +params['start fillet'] || 0, true); o += 8;
        dv.setFloat64(o, +params['end fillet'] || 0, true); o += 8;
        dv.setFloat64(o, +params.angle || 0, true); o += 8;
        if (hasAxis) {
            for (let i = 0; i < 16; i++) { dv.setFloat64(o, +axis[i], true); o += 8; }
        }
        dv.setUint32(o, recs.length, true); o += 4;
        for (const r of recs) o = writeCageRecord(buf, dv, o, r);
        return buf;
    }

    function unpackSgo1(bytes) {
        const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 5 || dv.getUint32(0, true) !== 0x314f4753) {
            throw new Error('Invalid SGO1 spline generate response');
        }
        const ref = { o: 4 };
        const rd32 = () => { const v = dv.getUint32(ref.o, true); ref.o += 4; return v; };
        const rdF32 = () => { const v = dv.getFloat32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = dv.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => {
            const n = rd32();
            const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : '';
            ref.o += n;
            return s;
        };
        const rflags = bytes[ref.o++];
        const out = {};
        let mainSIds = [];
        if (rflags & 1) {
            const c = readCageRecord(bytes, dv, ref);
            out.data = c.cage;
            mainSIds = c.sIds;
        }
        if (rflags & 2) {
            const sc = rd32();
            const sources = new Array(sc);
            for (let i = 0; i < sc; i++) sources[i] = readCageRecord(bytes, dv, ref).cage;
            out.sources = sources;
        }
        if (rflags & 4) {
            const fl = bytes[ref.o++];
            const fl2 = bytes[ref.o++];
            const status = rdStr();
            const generatedFamily = rdStr();
            const planarRule = rdStr();
            const generatedCells = rd32();
            const constructionSources = rd32();
            const independentSources = rd32();
            const sweepRows = rd32();
            const kindCount = rd32();
            const kinds = {};
            for (let i = 0; i < kindCount; i++) kinds[rdStr()] = rd32();
            const readSegList = () => {
                const n = rd32();
                const arr = new Array(n);
                for (let i = 0; i < n; i++) arr[i] = mainSIds[rd32()];
                return arr;
            };
            const boundaryEdges = readSegList();
            const unusedEdges = readSegList();
            const unresolvedBoundary = readSegList();
            const fillCount = rd32();
            const kindNames = ['general', 'planar', 'quad', 'translation', 'ruled'];
            const fills = new Array(fillCount);
            for (let i = 0; i < fillCount; i++) {
                const idRaw = rdStr();
                const ffl = bytes[ref.o++];
                const sk = bytes[ref.o++];
                const gk = bytes[ref.o++];
                const qmb = bytes[ref.o++];
                const sides = rd32();
                const w = (ffl & 8) ? [rd64(), rd64(), rd64(), rd64()] : null;
                const lc = rd32();
                const loops = new Array(lc);
                for (let j = 0; j < lc; j++) {
                    const rc = rd32();
                    const lp = new Array(rc);
                    for (let k = 0; k < rc; k++) {
                        const eIdx = rd32();
                        const rev = bytes[ref.o++] !== 0;
                        lp[k] = { edge: mainSIds[eIdx], reversed: rev };
                    }
                    loops[j] = lp;
                }
                const fill = {
                    id: /^\d+$/.test(idRaw) ? Number(idRaw) : idRaw,
                    planar: (ffl & 1) !== 0,
                    sides,
                    loops,
                    surfaceKind: kindNames[sk] || 'general',
                };
                if (ffl & 2) fill.generated = true;
                if (gk === 2) fill.grid = 'lathe';
                else if (gk === 1) fill.grid = 'sweep';
                if (ffl & 4) {
                    const quad = { mode: qmb & 1, base: (qmb >> 1) & 1 };
                    if (w) quad.w = w;
                    if (ffl & 16) quad.flat = true;
                    fill.quad = quad;
                }
                fills[i] = fill;
            }
            const diagnostics = {
                cycleSearchComplete: (fl & 4) !== 0,
                candidateCapReached: (fl & 8) !== 0,
            };
            if (generatedFamily) diagnostics.generatedFamily = generatedFamily;
            if (status) {
                diagnostics.generatedCells = generatedCells;
                diagnostics.knownSurfaceKinds = kinds;
                if (fl & 16) diagnostics.selectionSearchComplete = (fl & 32) !== 0;
                if (fl & 64) diagnostics.forcedSelection = (fl & 128) !== 0;
                if (planarRule) diagnostics.planarRule = planarRule;
                diagnostics.unresolvedBoundary = unresolvedBoundary;
                if (fl2 & 1) diagnostics.geometricIntersectionCheck = (fl2 & 2) !== 0;
            } else {
                diagnostics.constructionSources = constructionSources;
                diagnostics.independentSources = independentSources;
            }
            const resolved = { fills, diagnostics };
            if (fl & 2) resolved.sweepRows = sweepRows;
            if (status) {
                resolved.status = status;
                resolved.sourceClosed = (fl & 1) !== 0;
                resolved.holes = [];
                resolved.boundaryEdges = boundaryEdges;
                resolved.unusedEdges = unusedEdges;
            }
            out.resolved = resolved;
        }
        if (rflags & 8) {
            const vertexCount = rd32();
            const triCount = rd32();
            const cells = rd32();
            const independentSources = rd32();
            const profileReused = bytes[ref.o++] !== 0;
            const boundsMin = [rdF32(), rdF32(), rdF32()];
            const boundsMax = [rdF32(), rdF32(), rdF32()];
            const vFloatCount = rd32();
            const vCopy = bytes.slice(ref.o, ref.o + vFloatCount * 4);
            ref.o += vFloatCount * 4;
            const idxCount = rd32();
            const iCopy = bytes.slice(ref.o, ref.o + idxCount * 4);
            ref.o += idxCount * 4;
            const hardCount = rd32();
            const hCopy = bytes.slice(ref.o, ref.o + hardCount * 4);
            ref.o += hardCount * 4;
            out.direct = true;
            out.surface = {
                vertices: new Float32Array(vCopy.buffer),
                indices: new Uint32Array(iCopy.buffer),
                patchHardEdges: new Uint32Array(hCopy.buffer),
                boundsMin,
                boundsMax,
                nativeExact: true,
                tasks: new Uint8Array(0),
                packets: new Float32Array(0),
                report: {
                    backend: 'planar-extrude',
                    cells,
                    gpuCells: 0,
                    cpuCells: 0,
                    vertices: vertexCount,
                    triangles: triCount,
                    profileReused,
                    buildMs: 0,
                    diagnostics: {
                        generatedFamily: 'extrude',
                        directPlanar: true,
                        independentSources,
                        cycleSearchComplete: true,
                        candidateCapReached: false,
                    },
                },
            };
        }
        if (rflags & 16) out.delta = [rd64(), rd64(), rd64()];
        if (rflags & 32) {
            const pCount = rd32();
            const pCopy = bytes.slice(ref.o, ref.o + pCount * 8);
            ref.o += pCount * 8;
            out.parameters = new Float64Array(pCopy.buffer);
        }
        if (rflags & 64) out.profileToken = rd32();
        if (rflags & 128) out.resolved = unpackCgo1(bytes.subarray(ref.o), out.data, null);
        return out;
    }

    function encodeCageCellsInfo(data, sIdx) {
        const sc = data?.sourceCells;
        if (!Array.isArray(sc) || !sc.length) return { mode: 0, size: 1, cells: null };
        if (Array.isArray(sc[0])) {
            const enc = sc.map((t) => [textEncoder.encode(String(t[0] ?? '')), textEncoder.encode(String(t[1] ?? '')), textEncoder.encode(String(t[2] ?? ''))]);
            let size = 1 + 4;
            for (const t of enc) size += 12 + t[0].byteLength + t[1].byteLength + t[2].byteLength;
            return { mode: 2, size, cells: enc };
        }
        let size = 1 + 4;
        for (const c of sc) {
            const loops = c?.loops || [];
            size += 4;
            for (const lp of loops) size += 4 + lp.length * 5;
        }
        return { mode: 1, size, cells: sc, sIdx };
    }

    function writeCageCellsInfo(buf, dv, o, info) {
        buf[o++] = info.mode;
        if (info.mode === 0) return o;
        if (info.mode === 2) {
            dv.setUint32(o, info.cells.length, true); o += 4;
            for (const t of info.cells) {
                for (let k = 0; k < 3; k++) {
                    dv.setUint32(o, t[k].byteLength, true); o += 4;
                    buf.set(t[k], o); o += t[k].byteLength;
                }
            }
            return o;
        }
        dv.setUint32(o, info.cells.length, true); o += 4;
        for (const c of info.cells) {
            const loops = c?.loops || [];
            dv.setUint32(o, loops.length, true); o += 4;
            for (const lp of loops) {
                dv.setUint32(o, lp.length, true); o += 4;
                for (const r of lp) {
                    const ei = info.sIdx.get(r.edge);
                    if (ei === undefined) throw Error('Unknown spline boundary edge');
                    dv.setUint32(o, ei, true); o += 4;
                    buf[o++] = r.reversed ? 1 : 0;
                }
            }
        }
        return o;
    }

    function readCageCellsInfo(bytes, dv, ref, cage, sIds) {
        const mode = bytes[ref.o++];
        if (mode !== 0 && mode !== 1 && mode !== 2) throw Error('Invalid spline cells response');
        const rd32 = () => { const v = dv.getUint32(ref.o, true); ref.o += 4; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        if (mode === 1) {
            const cc = rd32();
            const cells = new Array(cc);
            for (let i = 0; i < cc; i++) {
                const lc = rd32();
                const loops = new Array(lc);
                for (let j = 0; j < lc; j++) {
                    const rc = rd32();
                    const lp = new Array(rc);
                    for (let k = 0; k < rc; k++) {
                        const ei = rd32();
                        const rev = bytes[ref.o++] !== 0;
                        lp[k] = { edge: sIds[ei], reversed: rev };
                    }
                    loops[j] = lp;
                }
                cells[i] = { loops };
            }
            cage.sourceCells = cells;
        } else if (mode === 2) {
            const tc = rd32();
            const tris = new Array(tc);
            for (let i = 0; i < tc; i++) tris[i] = [rdStr(), rdStr(), rdStr()];
            cage.sourceCells = tris;
        }
    }

    function readOutlinePlane(bytes, dv, ref) {
        const rd64 = () => { const v = dv.getFloat64(ref.o, true); ref.o += 8; return v; };
        const origin = [rd64(), rd64(), rd64()];
        const normal = [rd64(), rd64(), rd64()];
        const u = [rd64(), rd64(), rd64()];
        const v = [rd64(), rd64(), rd64()];
        const maxError = rd64();
        const tolerance = rd64();
        const pfl = bytes[ref.o++];
        const pl = { origin, normal, u, v, maxError, tolerance, planar: (pfl & 1) !== 0 };
        if (pfl & 2) pl.collinear = true;
        if (pfl & 4) pl.scale = rd64();
        return pl;
    }

    function readOutlineAnalysis(bytes, dv, ref) {
        const rd32 = () => { const v = dv.getUint32(ref.o, true); ref.o += 4; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const ok = bytes[ref.o++] !== 0;
        const reason = rdStr();
        const cc = rd32();
        const chains = new Array(cc);
        for (let i = 0; i < cc; i++) {
            const closed = bytes[ref.o++] !== 0;
            const ec = rd32();
            const edges = new Array(ec);
            for (let j = 0; j < ec; j++) edges[j] = { id: rdStr(), reversed: bytes[ref.o++] !== 0 };
            const vc = rd32();
            const vertices = new Array(vc);
            for (let j = 0; j < vc; j++) vertices[j] = rdStr();
            chains[i] = { closed, edges, vertices };
        }
        const hasPlane = bytes[ref.o++] !== 0;
        const plane = hasPlane ? readOutlinePlane(bytes, dv, ref) : null;
        return { ok, reason: reason || null, chains, plane };
    }

    function packSlc1(data, options) {
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const cells = encodeCageCellsInfo(data, rec.sIdx);
        const hasProj = !!options.projection && !options.plan;
        const hasSegs = Array.isArray(options.segments);
        const hasCells = Array.isArray(options.cells);
        const planOnly = !!options.planOnly;
        const hasPlan = !!options.plan;
        const hasVis = !!options.visible;
        const hasMotion = !!data?.motionFrames;
        const flags = (hasProj ? 1 : 0) | (hasSegs ? 2 : 0) | (hasCells ? 4 : 0) | (planOnly ? 8 : 0) | (hasPlan ? 16 : 0) | (hasVis ? 32 : 0) | (hasMotion ? 64 : 0);
        const encStrs = (arr) => (arr || []).map((s) => textEncoder.encode(String(s ?? '')));
        const segB = hasSegs ? encStrs(options.segments) : [];
        const planHits = hasPlan ? (options.plan.hits || []).map((h) => ({ seg: textEncoder.encode(String(h.segment ?? '')), t: +h.t, v: textEncoder.encode(String(h.vertex ?? '')), index: h.index >>> 0 })) : [];
        const planHoles = hasPlan ? encStrs(options.plan.holeEdges || []) : [];
        const line = hasProj ? (options.line || []) : [];
        let size = 4 + 1 + rec.size + cells.size;
        if (hasProj) size += 16 * 8 + 3 * 8 + 1 + 2 * 8 + 4 + line.length * 16;
        if (hasSegs) { size += 4; for (const b of segB) size += 4 + b.byteLength; }
        if (hasCells) size += 4 + options.cells.length * 4;
        if (hasPlan) {
            size += 4 + (options.plan.points?.length || 0) * 24;
            size += 4; for (const h of planHits) size += 4 + h.seg.byteLength + 8 + 4 + h.v.byteLength + 4;
            size += 4 + (options.plan.bridges?.length || 0) * 12;
            size += 4; for (const b of planHoles) size += 4 + b.byteLength;
        }
        if (hasVis) size += 4 + options.visible.length;
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        const wStr = (b) => { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; };
        buf[o++] = 0x53; buf[o++] = 0x4c; buf[o++] = 0x43; buf[o++] = 0x31; // "SLC1"
        buf[o++] = flags;
        o = writeCageRecord(buf, d, o, rec);
        o = writeCageCellsInfo(buf, d, o, cells);
        if (hasProj) {
            const pr = options.projection;
            for (let i = 0; i < 16; i++) { d.setFloat64(o, +pr.frame[i], true); o += 8; }
            d.setFloat64(o, +pr.cx, true); o += 8;
            d.setFloat64(o, +pr.cy, true); o += 8;
            d.setFloat64(o, +pr.pixels, true); o += 8;
            buf[o++] = pr.ortho ? 1 : 0;
            d.setFloat64(o, +pr.near, true); o += 8;
            d.setFloat64(o, +pr.far, true); o += 8;
            d.setUint32(o, line.length, true); o += 4;
            for (let i = 0; i < line.length; i++) { d.setFloat64(o, +line[i][0], true); o += 8; d.setFloat64(o, +line[i][1], true); o += 8; }
        }
        if (hasSegs) { d.setUint32(o, segB.length, true); o += 4; for (const b of segB) wStr(b); }
        if (hasCells) { d.setUint32(o, options.cells.length, true); o += 4; for (const c of options.cells) { d.setUint32(o, c >>> 0, true); o += 4; } }
        if (hasPlan) {
            const pts = options.plan.points || [];
            d.setUint32(o, pts.length, true); o += 4;
            for (const p of pts) { d.setFloat64(o, +p[0], true); o += 8; d.setFloat64(o, +p[1], true); o += 8; d.setFloat64(o, +p[2], true); o += 8; }
            d.setUint32(o, planHits.length, true); o += 4;
            for (const h of planHits) { wStr(h.seg); d.setFloat64(o, h.t, true); o += 8; wStr(h.v); d.setUint32(o, h.index, true); o += 4; }
            const brs = options.plan.bridges || [];
            d.setUint32(o, brs.length, true); o += 4;
            for (const b of brs) { d.setUint32(o, b.a >>> 0, true); o += 4; d.setUint32(o, b.b >>> 0, true); o += 4; d.setUint32(o, b.probe >>> 0, true); o += 4; }
            d.setUint32(o, planHoles.length, true); o += 4;
            for (const b of planHoles) wStr(b);
        }
        if (hasVis) {
            d.setUint32(o, options.visible.length, true); o += 4;
            for (let i = 0; i < options.visible.length; i++) buf[o++] = options.visible[i] ? 1 : 0;
        }
        return buf;
    }

    function unpackSlco(bytes, inputData) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 5 || d.getUint32(0, true) !== 0x4f434c53) throw new Error('Invalid SLCO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = d.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const kind = bytes[ref.o++];
        if (kind === 1) {
            const pc = rd32(); const points = new Array(pc);
            for (let i = 0; i < pc; i++) points[i] = [rd64(), rd64(), rd64()];
            const hc = rd32(); const hits = new Array(hc);
            for (let i = 0; i < hc; i++) {
                const segment = rdStr(), t = rd64(), v = rdStr(), index = rd32();
                hits[i] = { segment, t, vertex: v || null, index };
            }
            const bc = rd32(); const bridges = new Array(bc);
            for (let i = 0; i < bc; i++) bridges[i] = { a: rd32(), b: rd32(), probe: rd32() };
            const hlc = rd32(); const holeEdges = new Array(hlc);
            for (let i = 0; i < hlc; i++) holeEdges[i] = rdStr();
            return { points, hits, bridges, holeEdges };
        }
        const changed = bytes[ref.o++] !== 0;
        let outData = inputData;
        if (changed) {
            const c = readCageRecord(bytes, d, ref);
            readCageCellsInfo(bytes, d, ref, c.cage, c.sIds);
            outData = c.cage;
        }
        const vc = rd32(); const vertices = new Array(vc);
        for (let i = 0; i < vc; i++) vertices[i] = rdStr();
        const sc = rd32(); const segments = new Array(sc);
        for (let i = 0; i < sc; i++) segments[i] = rdStr();
        return { data: outData, vertices, segments, changed };
    }

    function packSbv1(args) {
        const data = args.data;
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const cells = encodeCageCellsInfo(data, rec.sIdx);
        const verts = (args.vertices || []).map((s) => textEncoder.encode(String(s)));
        const edges = (args.edges || []).map((s) => textEncoder.encode(String(s)));
        let size = 4 + 1 + 8 + 4 + 4 + rec.size + cells.size;
        for (const b of verts) size += 4 + b.byteLength;
        for (const b of edges) size += 4 + b.byteLength;
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        const wStr = (b) => { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; };
        buf[o++] = 0x53; buf[o++] = 0x42; buf[o++] = 0x56; buf[o++] = 0x31; // "SBV1"
        buf[o++] = (args.curve ? 1 : 0) | (args.round !== false ? 2 : 0);
        d.setFloat64(o, +args.size || 0, true); o += 8;
        d.setUint32(o, verts.length, true); o += 4;
        for (const b of verts) wStr(b);
        d.setUint32(o, edges.length, true); o += 4;
        for (const b of edges) wStr(b);
        o = writeCageRecord(buf, d, o, rec);
        o = writeCageCellsInfo(buf, d, o, cells);
        return buf;
    }

    function unpackSbvo(bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 8 || d.getUint32(0, true) !== 0x4f564253) throw new Error('Invalid SBVO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = d.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const c = readCageRecord(bytes, d, ref);
        readCageCellsInfo(bytes, d, ref, c.cage, c.sIds);
        const isCurve = bytes[ref.o++] !== 0;
        let selection = null;
        if (isCurve) {
            const sc = rd32();
            selection = new Array(sc);
            for (let i = 0; i < sc; i++) selection[i] = rdStr();
        }
        const amount = rd64(), limit = rd64(), vertices = rd32(), edges = rd32(), faces = rd32();
        if (isCurve) return { data: c.cage, selection, report: { curve: true, amount, limit, vertices, edges } };
        return { data: c.cage, report: { amount, limit, edges, faces } };
    }

    function packOutlineCageReq(tagStr, distance, hasDistance, data, segmentIds, options, flexibleFlag) {
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const segB = (segmentIds || []).map((s) => textEncoder.encode(String(s)));
        const hasN = Array.isArray(options?.normal) && options.normal.length >= 3;
        const hasT = options?.tolerance !== null && options?.tolerance !== undefined && Number.isFinite(+options.tolerance);
        const hasFT = options?.fitTolerance !== null && options?.fitTolerance !== undefined && Number.isFinite(+options.fitTolerance);
        const flags = (hasN ? 1 : 0) | (hasT ? 2 : 0) | (hasFT ? 4 : 0) | (flexibleFlag ? 8 : 0);
        let size = 4 + (hasDistance ? 8 : 0) + 1 + (hasN ? 24 : 0) + (hasT ? 8 : 0) + (hasFT ? 8 : 0) + 4 + rec.size;
        for (const b of segB) size += 4 + b.byteLength;
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        for (let i = 0; i < 4; i++) buf[o++] = tagStr.charCodeAt(i);
        if (hasDistance) { d.setFloat64(o, Number(distance), true); o += 8; }
        buf[o++] = flags;
        if (hasN) { d.setFloat64(o, +options.normal[0], true); o += 8; d.setFloat64(o, +options.normal[1], true); o += 8; d.setFloat64(o, +options.normal[2], true); o += 8; }
        if (hasT) { d.setFloat64(o, +options.tolerance, true); o += 8; }
        if (hasFT) { d.setFloat64(o, +options.fitTolerance, true); o += 8; }
        d.setUint32(o, segB.length, true); o += 4;
        for (const b of segB) { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; }
        o = writeCageRecord(buf, d, o, rec);
        return buf;
    }

    function packSoa1(data, segmentIds, options) {
        return packOutlineCageReq('SOA1', 0, false, data, segmentIds, { normal: options?.normal, tolerance: options?.tolerance }, false);
    }
    function unpackSoao(bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 6 || d.getUint32(0, true) !== 0x4f414f53) throw new Error('Invalid SOAO response');
        return readOutlineAnalysis(bytes, d, { o: 4 });
    }
    function packSop1(data, segmentIds, options, flexible) {
        return packOutlineCageReq('SOP1', 0, false, data, segmentIds, options, flexible);
    }
    function unpackSopo(bytes, data, segmentIds, options, flexible) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 10 || d.getUint32(0, true) !== 0x4f504f53) throw new Error('Invalid SOPO response');
        const ref = { o: 4 };
        const handle = d.getUint32(ref.o, true); ref.o += 4;
        const is3D = bytes[ref.o++] !== 0;
        const plane = readOutlinePlane(bytes, d, ref);
        const analysis = readOutlineAnalysis(bytes, d, ref);
        return { _handle: handle, _data: data, _segmentIds: segmentIds, _options: options, _flexible: flexible, mode: is3D ? '3d' : 'planar', plane, analysis };
    }
    function packSox1(data, segmentIds, options) {
        return packOutlineCageReq('SOX1', options?.distance ?? 0, true, data, segmentIds, options, !!options?.inner);
    }
    function unpackSoxo(bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 8 || d.getUint32(0, true) !== 0x4f584f53) throw new Error('Invalid SOXO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = d.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const rdStrList = () => { const n = rd32(); const a = new Array(n); for (let i = 0; i < n; i++) a[i] = rdStr(); return a; };
        const c = readCageRecord(bytes, d, ref);
        const gVerts = rdStrList(), gSegs = rdStrList();
        const cc = rd32(); const components = new Array(cc);
        for (let i = 0; i < cc; i++) {
            const closed = bytes[ref.o++] !== 0;
            components[i] = { closed, vertices: rdStrList(), segments: rdStrList(), sourceSegments: rdStrList() };
        }
        const hasPlane = bytes[ref.o++] !== 0;
        const plane = hasPlane ? readOutlinePlane(bytes, d, ref) : null;
        const repKind = bytes[ref.o++];
        let report = undefined;
        if (repKind === 1) report = readOutlineStats(bytes, d, ref);
        else if (repKind === 2) {
            report = { backend: rdStr(), inputCurves: rd32(), outputCurves: rd32(), offsetCurves: rd32(), joinCurves: rd32(), maxFitError: rd64(), milliseconds: rd64() };
        }
        const out = { data: c.cage, generated: { vertices: gVerts, segments: gSegs, components }, plane, remap: {} };
        if (report !== undefined) out.report = report;
        return out;
    }

    function packSrg1Options(options) {
        const o = options || {};
        const splitParts = o.splitParts !== false;
        const reqComplete = !!o.requireComplete;
        const groups = Array.isArray(o.groups) || ArrayBuffer.isView(o.groups) ? o.groups : null;
        const hasG = !!groups && groups.length > 0;
        const flags = (splitParts ? 1 : 0) | (reqComplete ? 2 : 0) | (hasG ? 4 : 0);
        const size = 4 + 1 + 24 + 4 + (hasG ? 4 + groups.length * 4 : 0);
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let p = 0;
        buf[p++] = 0x53; buf[p++] = 0x52; buf[p++] = 0x47; buf[p++] = 0x31; // "SRG1"
        buf[p++] = flags;
        d.setFloat64(p, Number.isFinite(+o.tolerance) && +o.tolerance > 0 ? +o.tolerance : 0, true); p += 8;
        d.setFloat64(p, Number.isFinite(+o.assemblyTolerance) && +o.assemblyTolerance > 0 ? +o.assemblyTolerance : 0, true); p += 8;
        d.setFloat64(p, Number.isFinite(+o.featureAngle) ? +o.featureAngle : 28, true); p += 8;
        d.setUint32(p, Number.isFinite(+o.angle) && +o.angle > 0 ? Math.round(+o.angle) >>> 0 : 0, true); p += 4;
        if (hasG) {
            d.setUint32(p, groups.length, true); p += 4;
            for (let i = 0; i < groups.length; i++) { d.setInt32(p, groups[i] | 0, true); p += 4; }
        }
        return buf;
    }

    function unpackSrgo(bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 6 || d.getUint32(0, true) !== 0x4f475253) throw new Error('Invalid SRGO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rdI32 = () => { const v = d.getInt32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = d.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const mode = bytes[ref.o++];
        const out = {};
        if (mode === 1) {
            const pc = rd32();
            const parts = new Array(pc);
            for (let i = 0; i < pc; i++) {
                const c = readCageRecord(bytes, d, ref);
                readCageCellsInfo(bytes, d, ref, c.cage, c.sIds);
                const closed = bytes[ref.o++] !== 0;
                const fc = rd32();
                const fCopy = bytes.slice(ref.o, ref.o + fc * 4); ref.o += fc * 4;
                parts[i] = { data: c.cage, closed, faces: new Uint32Array(fCopy.buffer) };
            }
            out.parts = parts;
        } else if (mode === 2) {
            const c = readCageRecord(bytes, d, ref);
            readCageCellsInfo(bytes, d, ref, c.cage, c.sIds);
            out.data = c.cage;
        } else {
            out.data = null;
        }
        const report = {
            tolerance: rd64(),
            inputTriangles: rd32(),
            unrecognizedTriangles: rd32(),
            degenerate: rd32(),
            duplicates: rd32(),
            nonManifold: rd32(),
            planes: rd32(),
            cylinders: rd32(),
            cones: rd32(),
            spheres: rd32(),
        };
        const rfl = bytes[ref.o++];
        if (rfl & 1) report.revolvedBands = rd32();
        if (rfl & 2) report.extrudedContours = rd32();
        if (rfl & 4) report.profileTolerance = rd64();
        report.vertices = rd32();
        report.segments = rd32();
        if (rfl & 8) report.planarLoops = rd32();
        if (rfl & 16) { report.components = rd32(); report.recognizedComponents = rd32(); }
        const fallback = rdStr();
        const retainedTriangles = rd32();
        if (fallback) { report.fallback = fallback; report.retainedTriangles = retainedTriangles; }
        if (rfl & 32) {
            report.candidateSurfaces = { planes: rd32(), cylinders: rd32(), cones: rd32(), spheres: rd32() };
        }
        if (rfl & 64) {
            report.sourceTopology = { components: rd32(), eulerCharacteristic: rdI32() };
        }
        const rc = rd32();
        const regions = new Array(rc);
        for (let i = 0; i < rc; i++) {
            const kind = rdStr(), triangles = rd32(), hasErr = bytes[ref.o++] !== 0;
            const rg = { kind, triangles };
            if (hasErr) rg.error = rd64();
            regions[i] = rg;
        }
        report.regions = regions;
        const reason = rdStr();
        if (reason) report.reason = reason;
        report.milliseconds = rd64();
        out.report = report;
        return out;
    }

    // --- Phase 3a-2 Wire Encoders / Decoders ---
    function cubicEdgeByteSize(e) {
        const pc = Array.isArray(e?.pieces) ? e.pieces.length : 0;
        const kc = pc > 0 && Array.isArray(e?.knots) ? e.knots.length : 0;
        return 4 * 24 + 4 + (pc > 0 ? pc * 4 * 24 + 4 + kc * 8 : 0);
    }

    function writeCubicEdge(d, o, e) {
        for (let k = 0; k < 4; k++) {
            const p = e[k];
            d.setFloat64(o, +p[0], true); o += 8;
            d.setFloat64(o, +p[1], true); o += 8;
            d.setFloat64(o, +p[2], true); o += 8;
        }
        const pc = Array.isArray(e?.pieces) ? e.pieces.length : 0;
        d.setUint32(o, pc >>> 0, true); o += 4;
        if (pc > 0) {
            for (let i = 0; i < pc; i++) {
                const piece = e.pieces[i];
                for (let k = 0; k < 4; k++) {
                    d.setFloat64(o, +piece[k][0], true); o += 8;
                    d.setFloat64(o, +piece[k][1], true); o += 8;
                    d.setFloat64(o, +piece[k][2], true); o += 8;
                }
            }
            const knots = Array.isArray(e.knots) ? e.knots : [];
            d.setUint32(o, knots.length >>> 0, true); o += 4;
            for (let i = 0; i < knots.length; i++) { d.setFloat64(o, +knots[i], true); o += 8; }
        }
        return o;
    }

    function packSpi1(edges, options = {}) {
        const arcMaps = Array.isArray(options?.arcMaps) ? options.arcMaps : null;
        const flags = (options?.interactive ? 1 : 0) | (arcMaps ? 2 : 0);
        let size = 4 + 1 + 4;
        for (const e of edges) size += cubicEdgeByteSize(e);
        if (arcMaps) {
            size += 4;
            for (const am of arcMaps) size += 4 + (am ? am.length * 16 : 0);
        }
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x50; buf[o++] = 0x49; buf[o++] = 0x31; // "SPI1"
        buf[o++] = flags;
        d.setUint32(o, edges.length >>> 0, true); o += 4;
        for (const e of edges) o = writeCubicEdge(d, o, e);
        if (arcMaps) {
            d.setUint32(o, arcMaps.length >>> 0, true); o += 4;
            for (const am of arcMaps) {
                const len = am ? am.length : 0;
                d.setUint32(o, len >>> 0, true); o += 4;
                for (let j = 0; j < len; j++) {
                    d.setFloat64(o, +am[j].t, true); o += 8;
                    d.setFloat64(o, +am[j].bezierT, true); o += 8;
                }
            }
        }
        return buf;
    }

    function unpackSpo1(bytes, spi1Bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 14 || d.getUint32(0, true) !== 0x314f5053) throw new Error('Invalid SPO1 response');
        let o = 4;
        const rd32 = () => { const v = d.getUint32(o, true); o += 4; return v; };
        const rd64 = () => { const v = d.getFloat64(o, true); o += 8; return v; };
        const handle = rd32();
        const n = rd32();
        const rfl = bytes[o++];
        const quadRuledBase = bytes[o++];
        const quadTranslation = (rfl & 1) !== 0;
        const quadRuled = (rfl & 2) ? { base: quadRuledBase, w: [rd64(), rd64(), rd64(), rd64()] } : null;
        const domain = new Array(n);
        for (let i = 0; i < n; i++) domain[i] = [rd64(), rd64()];
        const edges = new Array(n);
        for (let i = 0; i < n; i++) {
            const e = [[rd64(), rd64(), rd64()], [rd64(), rd64(), rd64()], [rd64(), rd64(), rd64()], [rd64(), rd64(), rd64()]];
            const pc = rd32();
            if (pc > 0) {
                const pieces = new Array(pc);
                for (let pi = 0; pi < pc; pi++) {
                    pieces[pi] = [[rd64(), rd64(), rd64()], [rd64(), rd64(), rd64()], [rd64(), rd64(), rd64()], [rd64(), rd64(), rd64()]];
                }
                const kc = rd32();
                const knots = new Array(kc);
                for (let ki = 0; ki < kc; ki++) knots[ki] = rd64();
                e.pieces = pieces;
                e.knots = knots;
            }
            edges[i] = e;
        }
        return { _handle: handle, _spi1: spi1Bytes, handle, n, quadTranslation, quadRuled, domain, edges };
    }

    function packSbc1(cell, opts = {}) {
        const edges = cell.edges;
        const samples = cell.samples;
        const hasSamples = Array.isArray(samples) && samples.length === edges.length;
        const fastPaths = cell.fastPaths !== false && opts.fastPaths !== false;
        const preview = !!(cell.preview || opts.preview);
        const angleMax = Math.round(cell.angleMax ?? opts.angleMax ?? 8) | 0;
        const probes = Math.round(cell.probes ?? opts.probes ?? 64) | 0;
        const maxVertices = (cell.maxVertices ?? opts.maxVertices ?? 250000) >>> 0;
        const axisStr = cell.axis ?? opts.axis ?? 'auto';
        const axis = axisStr === 'u' ? 1 : axisStr === 'v' ? 2 : 0;
        const encSamples = hasSamples ? samples.map((side) => side.map((s) => {
            const tan = s.exactTangent || s.tangent;
            const hasTan = Array.isArray(tan) && tan.length >= 3;
            const kKind = (s.key === null || s.key === undefined) ? 0 : (typeof s.key === 'number' ? 2 : 1);
            const kBytes = kKind ? textEncoder.encode(String(s.key)) : null;
            return {
                sfl: (hasTan ? 1 : 0) | (kKind << 1) | (s.stationary ? 8 : 0) | (s.precisionLimited ? 16 : 0),
                t: Number.isFinite(s.bezierT) ? +s.bezierT : (Number.isFinite(s.t) ? +s.t : 0),
                p: s.position || s.p,
                tan: hasTan ? tan : null,
                kBytes,
            };
        })) : null;
        let size = 4 + 1 + 4 + 4 + 4 + 1 + 4;
        for (const e of edges) size += cubicEdgeByteSize(e);
        if (encSamples) {
            size += 4;
            for (const side of encSamples) {
                size += 4;
                for (const s of side) {
                    size += 1 + 8 + 24 + (s.tan ? 24 : 0) + (s.kBytes ? 4 + s.kBytes.byteLength : 0);
                }
            }
        }
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x42; buf[o++] = 0x43; buf[o++] = 0x31; // "SBC1"
        buf[o++] = (hasSamples ? 1 : 0) | (fastPaths ? 2 : 0) | (preview ? 4 : 0);
        d.setInt32(o, angleMax, true); o += 4;
        d.setInt32(o, probes, true); o += 4;
        d.setUint32(o, maxVertices, true); o += 4;
        buf[o++] = axis;
        d.setUint32(o, edges.length >>> 0, true); o += 4;
        for (const e of edges) o = writeCubicEdge(d, o, e);
        if (encSamples) {
            d.setUint32(o, encSamples.length >>> 0, true); o += 4;
            for (const side of encSamples) {
                d.setUint32(o, side.length >>> 0, true); o += 4;
                for (const s of side) {
                    buf[o++] = s.sfl;
                    d.setFloat64(o, s.t, true); o += 8;
                    d.setFloat64(o, +s.p[0], true); o += 8;
                    d.setFloat64(o, +s.p[1], true); o += 8;
                    d.setFloat64(o, +s.p[2], true); o += 8;
                    if (s.tan) {
                        d.setFloat64(o, +s.tan[0], true); o += 8;
                        d.setFloat64(o, +s.tan[1], true); o += 8;
                        d.setFloat64(o, +s.tan[2], true); o += 8;
                    }
                    if (s.kBytes) {
                        d.setUint32(o, s.kBytes.byteLength, true); o += 4;
                        buf.set(s.kBytes, o); o += s.kBytes.byteLength;
                    }
                }
            }
        }
        return buf;
    }

    function unpackSbco(bytes, inputEdges, preview) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 34 || d.getUint32(0, true) !== 0x4f434253) throw new Error('Invalid SBCO response');
        let o = 4;
        const rd32 = () => { const v = d.getUint32(o, true); o += 4; return v; };
        const rdI32 = () => { const v = d.getInt32(o, true); o += 4; return v; };
        const rd64 = () => { const v = d.getFloat64(o, true); o += 8; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(o, o + n)) : ''; o += n; return s; };
        const rdKey = () => {
            const k = bytes[o++];
            if (!k) return null;
            const s = rdStr();
            return k === 2 ? Number(s) : s;
        };
        const patchHandle = rd32();
        const n = rd32();
        const boundaryCount = rd32();
        const vertCount = rd32();
        const triCount = rd32();
        const angleMax = rdI32();
        const probeBudget = rdI32();
        const rfl = bytes[o++];
        const quadRuledBase = bytes[o++];
        const flat = (rfl & 1) !== 0;
        const limited = (rfl & 2) !== 0;
        const quadTranslation = (rfl & 4) !== 0;
        const quadRuled = (rfl & 8) ? { base: quadRuledBase, w: [rd64(), rd64(), rd64(), rd64()] } : null;
        const area = rd64();
        const algorithm = rdStr();
        const method = rdStr();
        const parameterization = rdStr();
        const domain = new Array(n);
        for (let i = 0; i < n; i++) domain[i] = [rd64(), rd64()];
        const patchDomain = new Array(n);
        for (let i = 0; i < n; i++) patchDomain[i] = [rd64(), rd64()];
        const posLen = vertCount * 3;
        const positions = posLen ? new Float64Array(bytes.slice(o, o + posLen * 8).buffer) : new Float64Array(0);
        o += posLen * 8;
        const uvLen = vertCount * 2;
        const uv = uvLen ? new Float64Array(bytes.slice(o, o + uvLen * 8).buffer) : new Float64Array(0);
        o += uvLen * 8;
        const idxLen = triCount * 3;
        const indices = idxLen ? new Uint32Array(bytes.slice(o, o + idxLen * 4).buffer) : new Uint32Array(0);
        o += idxLen * 4;
        const boundaryKeys = new Array(boundaryCount);
        for (let i = 0; i < boundaryCount; i++) boundaryKeys[i] = rdKey();
        const sideIndices = new Array(n);
        const preparedSides = new Array(n);
        for (let k = 0; k < n; k++) {
            const sLen = rd32();
            sideIndices[k] = sLen ? new Uint32Array(bytes.slice(o, o + sLen * 4).buffer) : new Uint32Array(0);
            o += sLen * 4;
            const pLen = rd32();
            const ps = new Array(pLen);
            for (let j = 0; j < pLen; j++) {
                ps[j] = {
                    t: rd64(),
                    bezierT: rd64(),
                    p: [rd64(), rd64(), rd64()],
                    exactTangent: [rd64(), rd64(), rd64()],
                    s: rd64(),
                    key: rdKey(),
                };
            }
            preparedSides[k] = ps;
        }
        return {
            patchHandle, n, boundaryCount, vertexCount: vertCount, triangleCount: triCount,
            angleMax, probeBudget, flat, limited, quadTranslation, quadRuled, area,
            algorithm, method, parameterization, domain, patchDomain,
            positions, uv, indices, boundaryKeys, sideIndices, preparedSides,
            inputEdges, preview,
        };
    }

    function collectEdgeSamplesForLoops(loops, sIdx, sampleSegment) {
        if (typeof sampleSegment !== 'function') return null;
        const seen = new Set();
        const entries = [];
        let size = 4;
        for (const lp of loops) {
            for (const r of lp) {
                const eid = String(r.edge);
                if (seen.has(eid) || !sIdx.has(eid)) continue;
                seen.add(eid);
                const raw = sampleSegment(eid);
                if (!Array.isArray(raw) || raw.length < 2) continue;
                const list = raw.map((q, idx) => ({
                    t: Number.isFinite(q.bezierT ?? q.t) ? +(q.bezierT ?? q.t) : idx / (raw.length - 1),
                    p: q.position || q.p,
                    tan: q.exactTangent || q.tangent || [0, 0, 0],
                    index: idx >>> 0,
                    fl: (q.stationary ? 1 : 0) | (q.precisionLimited ? 2 : 0),
                }));
                entries.push([sIdx.get(eid), list]);
                size += 8 + list.length * (8 + 24 + 24 + 4 + 1);
            }
        }
        return entries.length ? { entries, size } : null;
    }

    function writeEdgeSamplesMap(buf, d, o, map) {
        d.setUint32(o, map.entries.length >>> 0, true); o += 4;
        for (const [segIdx, list] of map.entries) {
            d.setUint32(o, segIdx >>> 0, true); o += 4;
            d.setUint32(o, list.length >>> 0, true); o += 4;
            for (const q of list) {
                d.setFloat64(o, q.t, true); o += 8;
                d.setFloat64(o, +q.p[0], true); o += 8;
                d.setFloat64(o, +q.p[1], true); o += 8;
                d.setFloat64(o, +q.p[2], true); o += 8;
                d.setFloat64(o, +q.tan[0], true); o += 8;
                d.setFloat64(o, +q.tan[1], true); o += 8;
                d.setFloat64(o, +q.tan[2], true); o += 8;
                d.setUint32(o, q.index, true); o += 4;
                buf[o++] = q.fl;
            }
        }
        return o;
    }

    function packSbl1(data, fill, angle, sampleSegment, preview, creaseEdges) {
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const loops = fill?.loops || [];
        const samplesMap = collectEdgeSamplesForLoops(loops, rec.sIdx, sampleSegment);
        const creaseIdx = [];
        if (creaseEdges && creaseEdges.size) {
            for (const key of creaseEdges.keys()) {
                const k = String(key);
                if (rec.sIdx.has(k)) creaseIdx.push(rec.sIdx.get(k));
            }
        }
        const flags = (preview ? 1 : 0) | (fill?.planar ? 2 : 0) | (samplesMap ? 4 : 0) | (creaseIdx.length ? 8 : 0);
        let size = 4 + 4 + 1 + 4 + rec.size + 4;
        for (const lp of loops) size += 4 + lp.length * 5;
        if (samplesMap) size += samplesMap.size;
        if (creaseIdx.length) size += 4 + creaseIdx.length * 4;
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x42; buf[o++] = 0x4c; buf[o++] = 0x31; // "SBL1"
        d.setInt32(o, Math.round(+angle || 10) | 0, true); o += 4;
        buf[o++] = flags;
        d.setUint32(o, (fill?.sides || 0) >>> 0, true); o += 4;
        o = writeCageRecord(buf, d, o, rec);
        d.setUint32(o, loops.length >>> 0, true); o += 4;
        for (const lp of loops) {
            d.setUint32(o, lp.length >>> 0, true); o += 4;
            for (const r of lp) {
                const ei = rec.sIdx.has(String(r.edge)) ? rec.sIdx.get(String(r.edge)) : 0xffffffff;
                d.setUint32(o, ei, true); o += 4;
                buf[o++] = r.reversed ? 1 : 0;
            }
        }
        if (samplesMap) o = writeEdgeSamplesMap(buf, d, o, samplesMap);
        if (creaseIdx.length) {
            d.setUint32(o, creaseIdx.length >>> 0, true); o += 4;
            for (const ei of creaseIdx) { d.setUint32(o, ei >>> 0, true); o += 4; }
        }
        return { buf, sIdNames: rec.sEntries.map(([id]) => id) };
    }

    function unpackSblo(bytes, sIdNames) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 12 || d.getUint32(0, true) !== 0x4f4c4253) throw new Error('Invalid SBLO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = d.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const vCount = rd32();
        const positions = vCount ? new Float64Array(bytes.slice(ref.o, ref.o + vCount * 24).buffer) : new Float64Array(0);
        ref.o += vCount * 24;
        const iCount = rd32();
        const indices = iCount ? new Uint32Array(bytes.slice(ref.o, ref.o + iCount * 4).buffer) : new Uint32Array(0);
        ref.o += iCount * 4;
        const bCount = rd32();
        const boundary = new Array(bCount);
        for (let i = 0; i < bCount; i++) boundary[i] = [rdStr(), rd32()];
        const ctCount = rd32();
        const crossTangents = {};
        for (let i = 0; i < ctCount; i++) {
            const ei = rd32();
            const len = rd32();
            const vals = len ? new Float64Array(bytes.slice(ref.o, ref.o + len * 8).buffer) : new Float64Array(0);
            ref.o += len * 8;
            crossTangents[sIdNames[ei]] = vals;
        }
        const fl = bytes[ref.o++];
        let enclosure = null;
        if (fl & 1) enclosure = { min: [rd64(), rd64(), rd64()], max: [rd64(), rd64(), rd64()] };
        const report = readSplineCellReport(bytes, d, ref, textDecoder);
        return { positions, indices, boundary, crossTangents, report, enclosure };
    }

    function packSbf1(data, opts = {}) {
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const angle = Math.max(1, Math.min(180, Math.round(+opts.angle || +data?.approximation?.angle || 10)));
        const pre = opts.cells || null;
        const hasPre = !!pre;
        const allLoops = [];
        if (hasPre && Array.isArray(pre.fills)) {
            for (const f of pre.fills) for (const lp of (f.loops || [])) allLoops.push(lp);
        } else if (typeof opts.sampleSegment === 'function') {
            allLoops.push(rec.sEntries.map(([id]) => ({ edge: id })));
        }
        const samplesMap = collectEdgeSamplesForLoops(allLoops, rec.sIdx, opts.sampleSegment);
        let size = 4 + 4 + 1 + rec.size;
        if (hasPre) {
            size += 1 + 4;
            for (const f of (pre.fills || [])) {
                size += 4 + 1 + 4 + 4;
                for (const lp of (f.loops || [])) size += 4 + lp.length * 5;
            }
        }
        if (samplesMap) size += samplesMap.size;
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x42; buf[o++] = 0x46; buf[o++] = 0x31; // "SBF1"
        d.setInt32(o, angle | 0, true); o += 4;
        buf[o++] = (hasPre ? 1 : 0) | (samplesMap ? 2 : 0);
        o = writeCageRecord(buf, d, o, rec);
        if (hasPre) {
            const st = pre.status === 'closed-candidate' ? 2 : pre.status === 'surface-open' ? 1 : 0;
            buf[o++] = st;
            const fills = pre.fills || [];
            d.setUint32(o, fills.length >>> 0, true); o += 4;
            for (const f of fills) {
                d.setUint32(o, (Number(f.id) || 0) >>> 0, true); o += 4;
                buf[o++] = f.planar ? 1 : 0;
                d.setUint32(o, (f.sides || 0) >>> 0, true); o += 4;
                const lps = f.loops || [];
                d.setUint32(o, lps.length >>> 0, true); o += 4;
                for (const lp of lps) {
                    d.setUint32(o, lp.length >>> 0, true); o += 4;
                    for (const r of lp) {
                        const ei = rec.sIdx.has(String(r.edge)) ? rec.sIdx.get(String(r.edge)) : 0xffffffff;
                        d.setUint32(o, ei, true); o += 4;
                        buf[o++] = r.reversed ? 1 : 0;
                    }
                }
            }
        }
        if (samplesMap) o = writeEdgeSamplesMap(buf, d, o, samplesMap);
        return { buf };
    }

    function unpackSbfo(bytes, data, preCells, buildMs) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 12 || d.getUint32(0, true) !== 0x4f464253) throw new Error('Invalid SBFO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = d.getFloat64(ref.o, true); ref.o += 8; return v; };
        const posLen = rd32();
        const positions = posLen ? new Float32Array(bytes.slice(ref.o, ref.o + posLen * 4).buffer) : new Float32Array(0);
        ref.o += posLen * 4;
        const idxLen = rd32();
        const indices = idxLen ? new Uint32Array(bytes.slice(ref.o, ref.o + idxLen * 4).buffer) : new Uint32Array(0);
        ref.o += idxLen * 4;
        const meshValidation = {
            boundaryEdges: rd32(),
            nonManifoldEdges: rd32(),
            windingErrors: rd32(),
            degenerate: rd32(),
            volume: rd64(),
            components: rd32(),
        };
        const boundarySamples = rd32();
        const interiorVertices = rd32();
        const triangles = rd32();
        const loops = rd32();
        const frCount = rd32();
        const fillReports = new Array(frCount);
        for (let i = 0; i < frCount; i++) fillReports[i] = readSplineCellReport(bytes, d, ref, textDecoder);
        const hasCgo = bytes[ref.o++] !== 0;
        const s = hasCgo ? unpackCgo1(bytes.subarray(ref.o), data, null) : preCells;
        return {
            positions,
            indices,
            cells: s.fills,
            uv: [],
            report: {
                builder: 'surface-builder-345-r5',
                meshValidation,
                adapter: 'spline-cage',
                status: s.status,
                closed: s.status === 'closed-candidate',
                patchCells: s.fills.length,
                boundarySamples,
                interiorVertices,
                triangles,
                loops,
                fillReports,
                topologyDiagnostics: s.diagnostics,
                buildMilliseconds: buildMs,
            },
        };
    }

    function cachedProofByteSize(p) {
        if (!p) return 1;
        if (p.unknown) return 1 + 4 + textEncoder.encode(String(p.unknown)).byteLength;
        return 1 + 8 + 8 + 1;
    }

    function writeCachedProof(buf, d, o, p) {
        if (!p) { buf[o++] = 0; return o; }
        if (p.unknown) {
            buf[o++] = 1;
            const b = textEncoder.encode(String(p.unknown));
            d.setUint32(o, b.byteLength, true); o += 4;
            buf.set(b, o); o += b.byteLength;
            return o;
        }
        buf[o++] = 2;
        d.setFloat64(o, +p.shape, true); o += 8;
        d.setFloat64(o, +p.numeric, true); o += 8;
        buf[o++] = p.matched ? 1 : 0;
        return o;
    }

    function readCachedProof(bytes, d, ref) {
        const st = bytes[ref.o++];
        if (st === 0) return null;
        if (st === 1) {
            const n = d.getUint32(ref.o, true); ref.o += 4;
            const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : '';
            ref.o += n;
            return { unknown: s };
        }
        const shape = d.getFloat64(ref.o, true); ref.o += 8;
        const numeric = d.getFloat64(ref.o, true); ref.o += 8;
        const matched = bytes[ref.o++] !== 0;
        return { shape, numeric, matched };
    }

    function fillsWireSize(fills) {
        let size = 4;
        for (const f of fills) {
            size += 4 + 1 + 4 + 4;
            for (const lp of (f.loops || [])) size += 4 + lp.length * 5;
        }
        return size;
    }

    function writeFillsWire(buf, d, o, fills, sIdx) {
        d.setUint32(o, fills.length >>> 0, true); o += 4;
        for (const f of fills) {
            d.setUint32(o, (Number(f.id) || 0) >>> 0, true); o += 4;
            buf[o++] = f.planar ? 1 : 0;
            d.setUint32(o, (f.sides || 0) >>> 0, true); o += 4;
            const lps = f.loops || [];
            d.setUint32(o, lps.length >>> 0, true); o += 4;
            for (const lp of lps) {
                d.setUint32(o, lp.length >>> 0, true); o += 4;
                for (const r of lp) {
                    const ei = sIdx.has(String(r.edge)) ? sIdx.get(String(r.edge)) : 0xffffffff;
                    d.setUint32(o, ei, true); o += 4;
                    buf[o++] = r.reversed ? 1 : 0;
                }
            }
        }
        return o;
    }

    function packSac1Worker(state) {
        const data = state.data;
        const fills = state.cells.fills;
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const epLists = rec.sEntries.map(([id]) => state.params?.get(id) || []);
        let size = 4 + 1 + rec.size + fillsWireSize(fills);
        for (const ep of epLists) size += 4 + ep.length * 8;
        const cellMeta = new Array(fills.length);
        for (let i = 0; i < fills.length; i++) {
            const q = state.quads?.[i] || null;
            const cell = state.parts?.[i]?.cell || null;
            size += 1;
            if (q) size += 3 + (q.w ? 32 : 0) + 4 * 4 * 24;
            size += 1;
            let bEnc = null;
            let needGeom = false;
            if (cell) {
                const hasEnc = !!(cell.enclosure?.min && cell.enclosure?.max);
                const hasNatEnc = !!(cell.nativeEnclosure?.min && cell.nativeEnclosure?.max);
                const hasCached = !!cell.planarAccuracy;
                needGeom = !q && fills[i].planar && cell.planar && !hasCached && !!cell.positions && !!cell.indices;
                size += 1 + (hasEnc ? 48 : 0) + (hasNatEnc ? 48 : 0) + (hasCached ? cachedProofByteSize(cell.planarAccuracy) : 0);
                size += 12; // vc, ic, bc
                if (needGeom) {
                    size += cell.positions.length * 8 + cell.indices.length * 4;
                    bEnc = (cell.boundary || []).map(([k, id]) => [textEncoder.encode(String(k)), id >>> 0]);
                    for (const [kb] of bEnc) size += 4 + kb.byteLength + 4;
                }
                cellMeta[i] = { q, cell, hasEnc, hasNatEnc, hasCached, needGeom, bEnc };
            } else {
                cellMeta[i] = { q, cell: null };
            }
        }
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x41; buf[o++] = 0x43; buf[o++] = 0x31; // "SAC1"
        buf[o++] = 0; // Worker mode
        o = writeCageRecord(buf, d, o, rec);
        o = writeFillsWire(buf, d, o, fills, rec.sIdx);
        for (const ep of epLists) {
            d.setUint32(o, ep.length >>> 0, true); o += 4;
            for (let j = 0; j < ep.length; j++) { d.setFloat64(o, +ep[j], true); o += 8; }
        }
        for (let i = 0; i < fills.length; i++) {
            const m = cellMeta[i];
            if (m.q) {
                const q = m.q;
                buf[o++] = 1;
                buf[o++] = q.mode & 0xff;
                buf[o++] = q.base & 0xff;
                buf[o++] = (q.w ? 1 : 0) | (q.flat ? 2 : 0);
                if (q.w) for (let k = 0; k < 4; k++) { d.setFloat64(o, +q.w[k], true); o += 8; }
                for (let e = 0; e < 4; e++) for (let k = 0; k < 4; k++) {
                    const p = q.edges[e][k];
                    d.setFloat64(o, +p[0], true); o += 8;
                    d.setFloat64(o, +p[1], true); o += 8;
                    d.setFloat64(o, +p[2], true); o += 8;
                }
            } else {
                buf[o++] = 0;
            }
            if (m.cell) {
                const c = m.cell;
                buf[o++] = 1;
                buf[o++] = (c.planar ? 1 : 0) | (m.hasEnc ? 2 : 0) | (m.hasNatEnc ? 4 : 0) | (m.hasCached ? 8 : 0);
                if (m.hasEnc) {
                    for (let k = 0; k < 3; k++) { d.setFloat64(o, +c.enclosure.min[k], true); o += 8; }
                    for (let k = 0; k < 3; k++) { d.setFloat64(o, +c.enclosure.max[k], true); o += 8; }
                }
                if (m.hasNatEnc) {
                    for (let k = 0; k < 3; k++) { d.setFloat64(o, +c.nativeEnclosure.min[k], true); o += 8; }
                    for (let k = 0; k < 3; k++) { d.setFloat64(o, +c.nativeEnclosure.max[k], true); o += 8; }
                }
                if (m.hasCached) o = writeCachedProof(buf, d, o, c.planarAccuracy);
                if (m.needGeom) {
                    const vc = (c.positions.length / 3) >>> 0;
                    d.setUint32(o, vc, true); o += 4;
                    for (let k = 0; k < c.positions.length; k++) { d.setFloat64(o, +c.positions[k], true); o += 8; }
                    d.setUint32(o, c.indices.length >>> 0, true); o += 4;
                    for (let k = 0; k < c.indices.length; k++) { d.setUint32(o, c.indices[k] >>> 0, true); o += 4; }
                    d.setUint32(o, m.bEnc.length >>> 0, true); o += 4;
                    for (const [kb, id] of m.bEnc) {
                        d.setUint32(o, kb.byteLength, true); o += 4;
                        buf.set(kb, o); o += kb.byteLength;
                        d.setUint32(o, id, true); o += 4;
                    }
                } else {
                    d.setUint32(o, 0, true); o += 4;
                    d.setUint32(o, 0, true); o += 4;
                    d.setUint32(o, 0, true); o += 4;
                }
            } else {
                buf[o++] = 0;
            }
        }
        return buf;
    }

    function packSac1FastPatch(data, fills, edgeMap, edgeSubdivs, mode, localBounds, planarProofCache, cellSigs) {
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const hasBounds = !!(localBounds?.min && localBounds?.max);
        const hasCache = !!(planarProofCache && cellSigs);
        const fpFlags = (mode === 'organic' ? 1 : 0) | (hasBounds ? 2 : 0) | (hasCache ? 4 : 0);
        const cached = hasCache ? fills.map((_, i) => {
            const sig = cellSigs[i];
            return sig && planarProofCache.has(sig) ? planarProofCache.get(sig) : null;
        }) : null;
        let size = 4 + 1 + rec.size + fillsWireSize(fills) + 1 + 4 + rec.sEntries.length * 4 + (hasBounds ? 48 : 0);
        if (cached) for (const cp of cached) size += cachedProofByteSize(cp);
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x41; buf[o++] = 0x43; buf[o++] = 0x31; // "SAC1"
        buf[o++] = 1; // FastPatch mode
        o = writeCageRecord(buf, d, o, rec);
        o = writeFillsWire(buf, d, o, fills, rec.sIdx);
        buf[o++] = fpFlags;
        d.setUint32(o, rec.sEntries.length >>> 0, true); o += 4;
        for (let i = 0; i < rec.sEntries.length; i++) {
            const eid = edgeMap?.get(rec.sEntries[i][0]);
            const sub = (eid !== undefined && edgeSubdivs) ? Math.max(1, edgeSubdivs[eid] >>> 0) : 1;
            d.setUint32(o, sub >>> 0, true); o += 4;
        }
        if (hasBounds) {
            for (let k = 0; k < 3; k++) { d.setFloat64(o, +localBounds.min[k], true); o += 8; }
            for (let k = 0; k < 3; k++) { d.setFloat64(o, +localBounds.max[k], true); o += 8; }
        }
        if (cached) {
            for (const cp of cached) o = writeCachedProof(buf, d, o, cp);
        }
        return buf;
    }

    function unpackSaco(bytes, onPlanarProof) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 34 || d.getUint32(0, true) !== 0x4f434153) throw new Error('Invalid SACO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = d.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const rfl = bytes[ref.o++];
        const surfaceCertified = (rfl & 1) !== 0;
        const hasErrors = (rfl & 2) !== 0;
        const solidEnvelopeCertified = (rfl & 4) !== 0;
        const closedParameterization = (rfl & 8) !== 0;
        const boundaryMatched = (rfl & 16) !== 0;
        const hasEnclosingDomain = (rfl & 32) !== 0;
        const hasEnclosingError = (rfl & 64) !== 0;
        const surfaceError = rd64();
        const tessellationError = rd64();
        const numericError = rd64();
        const parameterComponents = rd32();
        const solidBand = rdStr();
        const reason = rdStr();
        const enclosingDomain = hasEnclosingDomain
            ? { min: [rd64(), rd64(), rd64()], max: [rd64(), rd64(), rd64()] }
            : null;
        const enclosingError = hasEnclosingError ? rd64() : null;
        const crCount = rd32();
        const coarseReasons = new Array(crCount);
        for (let i = 0; i < crCount; i++) coarseReasons[i] = rdStr();
        const cpCount = rd32();
        for (let i = 0; i < cpCount; i++) {
            const p = readCachedProof(bytes, d, ref);
            if (p && onPlanarProof) onPlanarProof(i, p);
        }
        if (!surfaceCertified) {
            return {
                version: 1,
                reference: 'cubic-surface-complex',
                surfaceCertified: false,
                surfaceError: null,
                tessellationError: null,
                numericError: null,
                solidEnvelopeCertified: false,
                reason: reason || 'SOURCE_ACCURACY_NUMERIC',
            };
        }
        return {
            version: 1,
            reference: 'cubic-surface-complex',
            surfaceCertified: true,
            surfaceError: hasErrors ? surfaceError : null,
            tessellationError: hasErrors ? tessellationError : null,
            numericError: hasErrors ? numericError : null,
            solidEnvelopeCertified,
            closedParameterization,
            parameterComponents,
            boundaryMatched,
            solidBand,
            enclosingDomain,
            enclosingError,
            coarseReasons,
            reason: reason || null,
        };
    }

    function packSdl1(data, opts = {}) {
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const vB = (opts.vertices || []).map((s) => textEncoder.encode(String(s)));
        const sB = (opts.segments || []).map((s) => textEncoder.encode(String(s)));
        const cells = data.version === 4 && data.sourceCells?.length ? encodeCageCellsInfo(data, rec.sIdx) : null;
        let size = (cells?.size || 0) + 4 + 1 + rec.size + 4 + 4;
        for (const b of vB) size += 4 + b.byteLength;
        for (const b of sB) size += 4 + b.byteLength;
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x44; buf[o++] = 0x4c; buf[o++] = 0x31; // "SDL1"
        buf[o++] = opts.dissolveDegree2 === false ? 0 : 1;
        o = writeCageRecord(buf, d, o, rec);
        d.setUint32(o, vB.length >>> 0, true); o += 4;
        for (const b of vB) { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; }
        d.setUint32(o, sB.length >>> 0, true); o += 4;
        for (const b of sB) { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; }
        if (cells) writeCageCellsInfo(buf, d, o, cells);
        return buf;
    }

    function unpackSdlo(bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 8 || d.getUint32(0, true) !== 0x4f4c4453) throw new Error('Invalid SDLO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const c = readCageRecord(bytes, d, ref);
        const vc = rd32(); const vertices = new Array(vc);
        for (let i = 0; i < vc; i++) vertices[i] = rdStr();
        const sc = rd32(); const segments = new Array(sc);
        for (let i = 0; i < sc; i++) segments[i] = rdStr();
        if (ref.o < bytes.length) readCageCellsInfo(bytes, d, ref, c.cage, c.sIds);
        return { data: c.cage, vertices, segments };
    }

    function packSwl1(data, target, source) {
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const cells = encodeCageCellsInfo(data, rec.sIdx);
        const tB = textEncoder.encode(String(target ?? ''));
        const sB = textEncoder.encode(String(source ?? ''));
        const buf = new Uint8Array(4 + 1 + 4 + tB.byteLength + 4 + sB.byteLength + rec.size + cells.size);
        const d = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x57; buf[o++] = 0x4c; buf[o++] = 0x31; // "SWL1"
        buf[o++] = data?.motionFrames ? 1 : 0;
        d.setUint32(o, tB.byteLength, true); o += 4; buf.set(tB, o); o += tB.byteLength;
        d.setUint32(o, sB.byteLength, true); o += 4; buf.set(sB, o); o += sB.byteLength;
        o = writeCageRecord(buf, d, o, rec);
        o = writeCageCellsInfo(buf, d, o, cells);
        return buf;
    }

    function unpackSwlo(bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 8 || d.getUint32(0, true) !== 0x4f4c5753) throw new Error('Invalid SWLO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const target = rdStr();
        const c = readCageRecord(bytes, d, ref);
        readCageCellsInfo(bytes, d, ref, c.cage, c.sIds);
        return { target, data: c.cage };
    }

    function packSsf1(data, vertices, action, anchor) {
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const hasAnchor = !!(anchor && anchor.segment != null);
        const aB = hasAnchor ? textEncoder.encode(String(anchor.segment)) : null;
        const vB = (vertices || []).map((s) => textEncoder.encode(String(s)));
        let size = 4 + 1 + (hasAnchor ? 4 + aB.byteLength + 1 : 0) + 4 + rec.size;
        for (const b of vB) size += 4 + b.byteLength;
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x53; buf[o++] = action === 'equal' ? 0x45 : 0x46; buf[o++] = 0x31;
        buf[o++] = (action === 'soft' ? 1 : 0) | (hasAnchor ? 2 : 0);
        if (hasAnchor) {
            d.setUint32(o, aB.byteLength, true); o += 4; buf.set(aB, o); o += aB.byteLength;
            buf[o++] = anchor.side === 'b' ? 1 : 0;
        }
        d.setUint32(o, vB.length >>> 0, true); o += 4;
        for (const b of vB) { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; }
        o = writeCageRecord(buf, d, o, rec);
        return buf;
    }

    function unpackSsfo(bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 8 || d.getUint32(0, true) !== 0x4f465353) throw new Error('Invalid SSFO response');
        return readCageRecord(bytes, d, { o: 4 }).cage;
    }

    function packSsq1(data, segments) {
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const sB = (segments || []).map((s) => textEncoder.encode(String(s)));
        const cells = data.version === 4 && data.sourceCells?.length ? encodeCageCellsInfo(data, rec.sIdx) : null;
        let size = (cells?.size || 0) + 4 + 4 + rec.size;
        for (const b of sB) size += 4 + b.byteLength;
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        buf[o++] = 0x53; buf[o++] = 0x53; buf[o++] = 0x51; buf[o++] = 0x31; // "SSQ1"
        d.setUint32(o, sB.length >>> 0, true); o += 4;
        for (const b of sB) { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; }
        o = writeCageRecord(buf, d, o, rec);
        if (cells) writeCageCellsInfo(buf, d, o, cells);
        return buf;
    }

    function unpackSsqo(bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 6 || d.getUint32(0, true) !== 0x4f515353) throw new Error('Invalid SSQO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const fl = bytes[ref.o++];
        const ok = (fl & 1) !== 0;
        const closed = (fl & 2) !== 0;
        const reason = rdStr();
        const sequence = rdStr();
        const sc = rd32();
        const segments = new Array(sc);
        for (let i = 0; i < sc; i++) segments[i] = rdStr();
        if (!ok) return { ok: false, reason };
        const c = readCageRecord(bytes, d, ref);
        if (ref.o < bytes.length) readCageCellsInfo(bytes, d, ref, c.cage, c.sIds);
        return { ok: true, sequence, segments, closed, data: c.cage };
    }

    function packSto1(data) {
        const rec = encodeCageRecord(data);
        rec.version = data?.version || 4;
        rec.nextId = data?.next || data?.nextId || 1;
        rec.approxAngle = data?.approximation?.angle;
        const buf = new Uint8Array(4 + rec.size);
        const d = new DataView(buf.buffer);
        buf[0] = 0x53; buf[1] = 0x54; buf[2] = 0x4f; buf[3] = 0x31; // "STO1"
        writeCageRecord(buf, d, 4, rec);
        return buf;
    }

    function unpackStoo(bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 8 || d.getUint32(0, true) !== 0x4f4f5453) throw new Error('Invalid STOO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rd64 = () => { const v = d.getFloat64(ref.o, true); ref.o += 8; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const rdStrList = () => { const n = rd32(); const a = new Array(n); for (let i = 0; i < n; i++) a[i] = rdStr(); return a; };
        const rdEdge = () => ({ id: rdStr(), from: rdStr(), to: rdStr(), reversed: bytes[ref.o++] !== 0 });
        const rdPlane = () => ({
            origin: [rd64(), rd64(), rd64()],
            normal: [rd64(), rd64(), rd64()],
            u: [rd64(), rd64(), rd64()],
            v: [rd64(), rd64(), rd64()],
            maxError: rd64(),
            tolerance: rd64(),
            planar: bytes[ref.o++] !== 0,
        });
        const compCount = rd32();
        const components = new Array(compCount);
        for (let i = 0; i < compCount; i++) components[i] = { vertices: rdStrList(), edges: rdStrList() };
        const contCount = rd32();
        const contours = new Array(contCount);
        for (let i = 0; i < contCount; i++) {
            const id = rdStr();
            const vertices = rdStrList();
            const ec = rd32(); const edges = new Array(ec);
            for (let j = 0; j < ec; j++) edges[j] = rdEdge();
            const fl = bytes[ref.o++];
            const plane = (fl & 2) ? rdPlane() : null;
            contours[i] = { id, vertices, edges, sides: edges.map((e) => [e]), plane, planar: (fl & 1) !== 0 };
        }
        const pcCount = rd32();
        const patchCells = new Array(pcCount);
        for (let i = 0; i < pcCount; i++) {
            const id = rdStr();
            const vertices = rdStrList();
            const ec = rd32(); const edges = new Array(ec);
            for (let j = 0; j < ec; j++) edges[j] = rdEdge();
            const lc = rd32(); const loops = new Array(lc);
            for (let j = 0; j < lc; j++) {
                const rc = rd32(); const lp = new Array(rc);
                for (let k = 0; k < rc; k++) lp[k] = rdEdge();
                loops[j] = lp;
            }
            const fl = bytes[ref.o++];
            const plane = (fl & 2) ? rdPlane() : null;
            patchCells[i] = { id, vertices, edges, sides: edges.map((e) => [e]), loops, planar: (fl & 1) !== 0, plane };
        }
        const warnings = rdStrList();
        return { components, contours, planarContours: contours.filter((c) => c.planar), patchCells, warnings };
    }

    function packSvl1(data) {
        const isV3 = (p) => Array.isArray(p) && p.length >= 3 && Number.isFinite(p[0]) && Number.isFinite(p[1]) && Number.isFinite(p[2]);
        const vE = Object.entries(data?.vertices || {});
        const fhE = Object.entries(data?.freeHandles || {});
        const sE = Object.entries(data?.segments || {});
        const seqs = Array.isArray(data?.sequences) ? data.sequences : [];
        const vRecs = vE.map(([id, p]) => {
            const ok = isV3(p);
            return { id: textEncoder.encode(String(id)), ok, p: ok ? p : [0, 0, 0] };
        });
        const fhRecs = fhE.map(([vid, fh]) => ({
            id: textEncoder.encode(String(vid)),
            ok: !!(fh && isV3(fh.in) && isV3(fh.out)),
        }));
        const sRecs = sE.map(([id, s]) => {
            const okH = !!(s && isV3(s.ha) && isV3(s.hb));
            const ang = s?.approximation?.angle;
            const hasA = Number.isFinite(+ang) && +ang !== 0;
            return {
                id: textEncoder.encode(String(id)),
                a: textEncoder.encode(String(s?.a ?? '')),
                b: textEncoder.encode(String(s?.b ?? '')),
                fl: (okH ? 1 : 0) | (s?.soft ? 2 : 0) | (hasA ? 4 : 0),
                ha: okH ? s.ha : [0, 0, 0],
                hb: okH ? s.hb : [0, 0, 0],
                ang: hasA ? +ang : 0,
            };
        });
        const qRecs = seqs.map((q) => ({
            id: textEncoder.encode(String(q?.id ?? '')),
            fl: (q?.closed ? 1 : 0) | (q?.first !== null && q?.first !== undefined ? 2 : 0),
            first: textEncoder.encode(q?.first !== null && q?.first !== undefined ? String(q.first) : ''),
            segs: (Array.isArray(q?.segments) ? q.segments : []).map((s) => textEncoder.encode(String(s ?? ''))),
        }));
        let size = 4 + 8 + 4 + 4 + 4 + 4;
        for (const v of vRecs) size += 4 + v.id.byteLength + 1 + 24;
        for (const f of fhRecs) size += 4 + f.id.byteLength + 1;
        for (const s of sRecs) size += 12 + s.id.byteLength + s.a.byteLength + s.b.byteLength + 1 + 48 + ((s.fl & 4) ? 8 : 0);
        for (const q of qRecs) {
            size += 4 + q.id.byteLength + 1 + 4 + q.first.byteLength + 4;
            for (const sb of q.segs) size += 4 + sb.byteLength;
        }
        const buf = new Uint8Array(size);
        const d = new DataView(buf.buffer);
        let o = 0;
        const wS = (b) => { d.setUint32(o, b.byteLength, true); o += 4; buf.set(b, o); o += b.byteLength; };
        const w3 = (p) => { d.setFloat64(o, +p[0], true); o += 8; d.setFloat64(o, +p[1], true); o += 8; d.setFloat64(o, +p[2], true); o += 8; };
        buf[o++] = 0x53; buf[o++] = 0x56; buf[o++] = 0x4c; buf[o++] = 0x31; // "SVL1"
        const aa = data?.approximation?.angle;
        d.setFloat64(o, Number.isFinite(+aa) && +aa !== 0 ? +aa : 10, true); o += 8;
        d.setUint32(o, vRecs.length >>> 0, true); o += 4;
        for (const v of vRecs) { wS(v.id); buf[o++] = v.ok ? 1 : 0; w3(v.p); }
        d.setUint32(o, fhRecs.length >>> 0, true); o += 4;
        for (const f of fhRecs) { wS(f.id); buf[o++] = f.ok ? 1 : 0; }
        d.setUint32(o, sRecs.length >>> 0, true); o += 4;
        for (const s of sRecs) {
            wS(s.id); wS(s.a); wS(s.b); buf[o++] = s.fl; w3(s.ha); w3(s.hb);
            if (s.fl & 4) { d.setFloat64(o, s.ang, true); o += 8; }
        }
        d.setUint32(o, qRecs.length >>> 0, true); o += 4;
        for (const q of qRecs) {
            wS(q.id); buf[o++] = q.fl; wS(q.first);
            d.setUint32(o, q.segs.length >>> 0, true); o += 4;
            for (const sb of q.segs) wS(sb);
        }
        return buf;
    }

    function unpackSvlo(bytes) {
        const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        if (bytes.byteLength < 25 || d.getUint32(0, true) !== 0x4f4c5653) throw new Error('Invalid SVLO response');
        const ref = { o: 4 };
        const rd32 = () => { const v = d.getUint32(ref.o, true); ref.o += 4; return v; };
        const rdStr = () => { const n = rd32(); const s = n ? textDecoder.decode(bytes.subarray(ref.o, ref.o + n)) : ''; ref.o += n; return s; };
        const rdStrList = () => { const n = rd32(); const a = new Array(n); for (let i = 0; i < n; i++) a[i] = rdStr(); return a; };
        const ok = bytes[ref.o++] !== 0;
        const errors = rdStrList();
        const warnings = rdStrList();
        const vertices = rd32();
        const segments = rd32();
        const sequences = rd32();
        const approximationPoints = rd32();
        return { ok, errors, warnings, vertices, segments, sequences, approximationPoints };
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

    let paRawPtr = 0, paOutValPtr = 0, paWorldPtr = 0, paPivotPtr = 0, paOutMatPtr = 0, paCtrlPtr = 0, paProjPtr = 0;
    let paTextPtr = 0, paKeysPtr = 0, paFramesPtr = 0, paValuesPtr = 0;
    let paTextCap = 0, paKeyCap = 0, paFrameCap = 0;
    function ensurePureAnimScratch(minText, minKeys, minFrames) {
        if (paRawPtr && minText <= paTextCap && minKeys <= paKeyCap && minFrames <= paFrameCap) return;
        const tCap = ((Math.max(16384, paTextCap * 2, minText) + 7) & ~7);
        const kCap = Math.max(64, paKeyCap * 2, minKeys);
        const fCap = Math.max(256, paFrameCap * 2, minFrames);
        const total = 632 + tCap + kCap * 64 + fCap * 16 + 16;
        const raw = ex.frame_wasm_alloc(total);
        if (!raw) throw new Error('WASM OOM');
        if (paRawPtr) ex.frame_wasm_free(paRawPtr);
        paRawPtr = raw;
        paOutValPtr = (raw + 7) & ~7;
        paWorldPtr = paOutValPtr + 8;
        paPivotPtr = paWorldPtr + 128;
        paOutMatPtr = paPivotPtr + 128;
        paCtrlPtr = paOutMatPtr + 128;
        paProjPtr = paCtrlPtr + 64;
        paTextPtr = paProjPtr + 176;
        paKeysPtr = paTextPtr + tCap;
        paFramesPtr = paKeysPtr + kCap * 64;
        paValuesPtr = paFramesPtr + fCap * 8;
        paTextCap = tCap;
        paKeyCap = kCap;
        paFrameCap = fCap;
    }
    function packPlainAxisKeys(ptr, keys) {
        const f64 = new Float64Array(mem.buffer);
        const u8 = new Uint8Array(mem.buffer);
        for (let i = 0; i < keys.length; i++) {
            const k = keys[i];
            const b = ptr + i * 64;
            const d = b >>> 3;
            const hasTout = k.tout !== null && k.tout !== undefined;
            const hasHout = k.hout !== null && k.hout !== undefined;
            const hasTin = k.tin !== null && k.tin !== undefined;
            const hasHin = k.hin !== null && k.hin !== undefined;
            f64[d + 0] = +k.frame;
            f64[d + 1] = +k.value;
            f64[d + 2] = hasTout ? +k.tout : 0;
            f64[d + 3] = hasHout ? +k.hout : 0;
            f64[d + 4] = hasTin ? +k.tin : 0;
            f64[d + 5] = hasHin ? +k.hin : 0;
            const m = typeof k.mode === 'number' ? k.mode : (k.mode === 'soft' ? 1 : k.mode === 'step' ? 2 : 0);
            u8[b + 48] = m;
            u8[b + 49] = k.auto ? 1 : 0;
            u8[b + 50] = hasTout ? 1 : 0;
            u8[b + 51] = hasHout ? 1 : 0;
            u8[b + 52] = hasTin ? 1 : 0;
            u8[b + 53] = hasHin ? 1 : 0;
            u8[b + 54] = 0;
            u8[b + 55] = 0;
            f64[d + 7] = 0;
        }
    }

    function createMorphHelpers(td, te) {
        function Writer(cap = 4096) {
            let buf = new Uint8Array(cap), d = new DataView(buf.buffer), o = 0;
            const grow = (n) => {
                if (o + n <= buf.byteLength) return;
                let nc = buf.byteLength * 2;
                while (nc < o + n) nc *= 2;
                const nb = new Uint8Array(nc);
                nb.set(buf.subarray(0, o));
                buf = nb;
                d = new DataView(buf.buffer);
            };
            return {
                tag(s) { grow(4); for (let i = 0; i < 4; i++) buf[o++] = s.charCodeAt(i); },
                u8(v) { grow(1); buf[o++] = v & 0xff; },
                u16(v) { grow(2); d.setUint16(o, v & 0xffff, true); o += 2; },
                u32(v) { grow(4); d.setUint32(o, v >>> 0, true); o += 4; },
                i32(v) { grow(4); d.setInt32(o, v | 0, true); o += 4; },
                i64(v) {
                    grow(8);
                    const n = Number(v);
                    d.setUint32(o, n >>> 0, true);
                    d.setInt32(o + 4, Math.floor(n / 4294967296) | 0, true);
                    o += 8;
                },
                f32(v) { grow(4); d.setFloat32(o, +v, true); o += 4; },
                f64(v) { grow(8); d.setFloat64(o, +v, true); o += 8; },
                v3(p) {
                    grow(24);
                    d.setFloat64(o, +(p?.[0] ?? 0), true);
                    d.setFloat64(o + 8, +(p?.[1] ?? 0), true);
                    d.setFloat64(o + 16, +(p?.[2] ?? 0), true);
                    o += 24;
                },
                str(s) {
                    const b = te.encode(String(s ?? ''));
                    grow(4 + b.byteLength);
                    d.setUint32(o, b.byteLength >>> 0, true); o += 4;
                    if (b.byteLength) { buf.set(b, o); o += b.byteLength; }
                },
                strList(arr) {
                    const list = arr ? (Array.isArray(arr) ? arr : [...arr]) : [];
                    this.u32(list.length);
                    for (let i = 0; i < list.length; i++) this.str(list[i]);
                },
                u64(v) {
                    grow(8);
                    const b = typeof v === 'bigint'
                        ? (v < 0n ? 0n : (v > 0xffffffffffffffffn ? 0xffffffffffffffffn : v))
                        : BigInt(Math.max(0, Number.isFinite(Number(v)) ? Math.trunc(Number(v)) : 0));
                    d.setUint32(o, Number(b & 0xffffffffn), true);
                    d.setUint32(o + 4, Number((b >> 32n) & 0xffffffffn), true);
                    o += 8;
                },
                raw(b) {
                    if (b?.byteLength) {
                        grow(b.byteLength);
                        buf.set(b instanceof Uint8Array ? b : new Uint8Array(b.buffer, b.byteOffset, b.byteLength), o);
                        o += b.byteLength;
                    }
                },
                finish() { return buf.subarray(0, o); },
            };
        }
        function Reader(bytes) {
            const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
            let o = 0;
            return {
                expectTag(s) {
                    if (o + 4 > bytes.byteLength) throw new Error('Truncated morph WASM response');
                    for (let i = 0; i < 4; i++) if (bytes[o + i] !== s.charCodeAt(i)) throw new Error('Invalid morph WASM tag');
                    o += 4;
                },
                u8() { return bytes[o++]; },
                u16() { const v = d.getUint16(o, true); o += 2; return v; },
                u32() { const v = d.getUint32(o, true); o += 4; return v; },
                u64() { const lo = d.getUint32(o, true), hi = d.getUint32(o + 4, true); o += 8; return hi * 4294967296 + lo; },
                pad8() { o = (o + 7) & ~7; },
                rem() { return bytes.byteLength - o; },
                sub(n) { const s = bytes.subarray(o, o + n); o += n; return s; },
                i32() { const v = d.getInt32(o, true); o += 4; return v; },
                f64() { const v = d.getFloat64(o, true); o += 8; return v; },
                v3() {
                    const x = d.getFloat64(o, true), y = d.getFloat64(o + 8, true), z = d.getFloat64(o + 16, true);
                    o += 24;
                    return [x, y, z];
                },
                str() {
                    const n = this.u32();
                    const s = n ? td.decode(bytes.subarray(o, o + n)) : '';
                    o += n;
                    return s;
                },
                strList() {
                    const n = this.u32(), a = new Array(n);
                    for (let i = 0; i < n; i++) a[i] = this.str();
                    return a;
                },
            };
        }
        function wPointMap(w, p) {
            const entries = [];
            if (p) for (const [id, pt] of Object.entries(p)) if (pt && pt.length >= 3) entries.push([id, pt]);
            w.u32(entries.length);
            for (const [id, pt] of entries) { w.str(id); w.v3(pt); }
        }
        function rPointMap(r) {
            const n = r.u32(), out = {};
            for (let i = 0; i < n; i++) { const id = r.str(); out[id] = r.v3(); }
            return out;
        }
        function wRef(w, ref) {
            const verts = Object.entries(ref?.vertices || {});
            w.u32(verts.length);
            for (const [id, p] of verts) { w.str(id); w.v3(p); }
            const segs = Object.entries(ref?.segments || {});
            w.u32(segs.length);
            for (const [id, s] of segs) {
                w.str(id); w.str(s?.a ?? ''); w.str(s?.b ?? '');
                w.v3(s?.ha || [0, 0, 0]); w.v3(s?.hb || [0, 0, 0]);
            }
            const fhs = Object.entries(ref?.freeHandles || {});
            w.u32(fhs.length);
            for (const [vid, fh] of fhs) {
                w.str(vid);
                const fl = (fh?.in ? 1 : 0) | (fh?.out ? 2 : 0);
                w.u8(fl);
                if (fl & 1) w.v3(fh.in);
                if (fl & 2) w.v3(fh.out);
            }
        }
        function rRef(r) {
            const vertices = {}, vc = r.u32();
            for (let i = 0; i < vc; i++) { const id = r.str(); vertices[id] = r.v3(); }
            const segments = {}, sc = r.u32();
            for (let i = 0; i < sc; i++) {
                const id = r.str(), a = r.str(), b = r.str(), ha = r.v3(), hb = r.v3();
                segments[id] = { id, a, b, ha, hb };
            }
            const freeHandles = {}, fc = r.u32();
            for (let i = 0; i < fc; i++) {
                const vid = r.str(), fl = r.u8(), fh = {};
                if (fl & 1) fh.in = r.v3();
                if (fl & 2) fh.out = r.v3();
                freeHandles[vid] = fh;
            }
            return { vertices, segments, freeHandles };
        }
        function wAnchor(w, a) {
            const ids = a?.ids || [], ws = a?.w || [];
            w.u32(ids.length);
            for (let i = 0; i < ids.length; i++) w.str(ids[i]);
            for (let i = 0; i < ids.length; i++) w.f64(ws[i] ?? 0);
            const hasOff = !!a?.offset;
            w.u8(hasOff ? 1 : 0);
            if (hasOff) w.v3(a.offset);
        }
        function rAnchor(r) {
            const n = r.u32(), ids = new Array(n), w = new Array(n);
            for (let i = 0; i < n; i++) ids[i] = r.str();
            for (let i = 0; i < n; i++) w[i] = r.f64();
            const hasOff = r.u8() !== 0;
            return hasOff ? { ids, w, offset: r.v3() } : { ids, w };
        }
        function wFrame(w, f) {
            wAnchor(w, f?.anchor);
            const ax = f?.axes || ['', '', ''];
            w.str(ax[0] ?? ''); w.str(ax[1] ?? ''); w.str(ax[2] ?? '');
        }
        function rFrame(r) {
            return { anchor: rAnchor(r), axes: [r.str(), r.str(), r.str()] };
        }
        function wRegion(w, rg) {
            w.strList(rg?.ids || []);
            w.str(rg?._key || '');
            wFrame(w, rg?.frame);
            w.u8(rg?.referenceFrame ? 1 : 0);
            const rot = rg?.r || [0, 0, 0, 1];
            w.f64(rot[0] ?? 0); w.f64(rot[1] ?? 0); w.f64(rot[2] ?? 0); w.f64(rot[3] ?? 1);
            w.v3(rg?.t || [0, 0, 0]);
            w.v3(rg?.s || [1, 1, 1]);
        }
        function rRegion(r) {
            const ids = r.strList();
            r.str(); // supportKey
            const frame = rFrame(r);
            const refFrame = r.u8() !== 0;
            const rot = [r.f64(), r.f64(), r.f64(), r.f64()];
            const t = r.v3(), s = r.v3();
            return refFrame ? { ids, frame, referenceFrame: true, r: rot, t, s } : { ids, frame, r: rot, t, s };
        }
        function wKey(w, k) {
            w.f64(k?.q ?? 0);
            const hasIn = k?.slopeIn !== undefined && Number.isFinite(+k.slopeIn);
            const hasOut = k?.slopeOut !== undefined && Number.isFinite(+k.slopeOut);
            w.u8((hasIn ? 1 : 0) | (hasOut ? 2 : 0));
            if (hasIn) w.f64(k.slopeIn);
            if (hasOut) w.f64(k.slopeOut);
            const regs = k?.regions || [];
            w.u32(regs.length);
            for (const rg of regs) wRegion(w, rg);
        }
        function rKey(r) {
            const q = r.f64(), fl = r.u8(), out = { q };
            if (fl & 1) out.slopeIn = r.f64();
            if (fl & 2) out.slopeOut = r.f64();
            const rc = r.u32();
            out.regions = new Array(rc);
            for (let i = 0; i < rc; i++) out.regions[i] = rRegion(r);
            return out;
        }
        function wOpt3(w, arr) {
            let mask = 0;
            const v = [0, 0, 0];
            for (let a = 0; a < 3; a++) {
                const x = arr[a];
                if (x !== null && x !== undefined && Number.isFinite(+x)) { mask |= (1 << a); v[a] = +x; }
            }
            w.u8(mask);
            w.f64(v[0]); w.f64(v[1]); w.f64(v[2]);
        }
        function wCurveKeyMeta(w, f, fields) {
            w.i32(Math.round(f));
            const hasAxes = Array.isArray(fields?.axes);
            const hasInterp = fields?.interp !== undefined;
            const interpSoft = fields?.interp !== 'hard';
            const hasModes = Array.isArray(fields?.modes);
            const m0 = fields?.modes?.[0] !== 'hard', m1 = fields?.modes?.[1] !== 'hard', m2 = fields?.modes?.[2] !== 'hard';
            const hasAuto = Array.isArray(fields?.auto);
            const a0 = !!fields?.auto?.[0], a1 = !!fields?.auto?.[1], a2 = !!fields?.auto?.[2];
            const hasTin = Array.isArray(fields?.tin), hasTout = Array.isArray(fields?.tout);
            const hasHin = Array.isArray(fields?.hin), hasHout = Array.isArray(fields?.hout);
            const fl = (hasAxes ? 1 : 0) | (hasInterp ? 2 : 0) | (interpSoft ? 4 : 0) |
                (hasModes ? 8 : 0) | (m0 ? 16 : 0) | (m1 ? 32 : 0) | (m2 ? 64 : 0) |
                (hasAuto ? 128 : 0) | (a0 ? 256 : 0) | (a1 ? 512 : 0) | (a2 ? 1024 : 0) |
                (hasTin ? 2048 : 0) | (hasTout ? 4096 : 0) | (hasHin ? 8192 : 0) | (hasHout ? 16384 : 0);
            w.u16(fl);
            if (hasAxes) { w.u8(fields.axes.length); for (const ax of fields.axes) w.u8(ax & 0xff); }
            if (hasTin) wOpt3(w, fields.tin);
            if (hasTout) wOpt3(w, fields.tout);
            if (hasHin) wOpt3(w, fields.hin);
            if (hasHout) wOpt3(w, fields.hout);
        }
        function wChannel(w, m) {
            const ns = m?._nativeSource;
            const curveMeta = m?.curveMeta ?? ns?.curveMeta;
            const transformGroups = m?.transformGroups ?? ns?.transformGroups;
            const keys = (m?.keys?.length ? m.keys : (m?.nativeCurves && ns?.keys ? ns.keys : (m?.keys || [])));
            w.str(m?.id || ''); w.str(m?.name || '');
            w.f64(m?.min ?? 0); w.f64(m?.max ?? 1); w.f64(m?.value ?? 0);
            w.u8(m?.interpolation === 'Linear' ? 0 : m?.interpolation === 'Spline' ? 2 : 1);
            w.u8((m?.nativeCurves ? 1 : 0) | (m?.directDeltas ? 2 : 0) | (m?.relativeHandles ? 4 : 0));
            const deltas = m?.deltas || [];
            w.u32(deltas.length);
            for (const row of deltas) { w.str(row[0]); w.v3(row[1]); }
            w.u32(keys.length);
            for (const k of keys) wKey(w, k);
            const cm = Object.entries(curveMeta || {});
            w.u32(cm.length);
            for (const [path, rows] of cm) {
                w.str(path);
                const arr = Array.isArray(rows) ? rows : [];
                w.u32(arr.length);
                for (const row of arr) wCurveKeyMeta(w, row[0], row[1] || {});
            }
            const tgs = transformGroups || [];
            w.u32(tgs.length);
            for (const g of tgs) { w.strList(g.ids || []); wFrame(w, g.frame); }
        }
        function wModel(w, tag) {
            wRef(w, tag?.reference);
            const ms = tag?.morphs || [];
            w.u32(ms.length);
            for (const m of ms) wChannel(w, m);
            const hasSub = Array.isArray(tag?._points);
            w.u8(hasSub ? 1 : 0);
            if (hasSub) w.strList(tag._points);
        }
        function callBytes(ex, alloc, takeBytes, fn, payload) {
            const p = alloc(payload);
            try { return takeBytes(fn(p, payload.byteLength >>> 0)); }
            finally { ex.frame_wasm_free(p); }
        }
        const ID16 = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
        return {
            morphAnchor(ex, alloc, takeBytes, p, center, preferred = []) {
                const w = Writer();
                w.tag('MRAN'); wPointMap(w, p); w.v3(center); w.strList(preferred);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_anchor, w.finish()));
                r.expectTag('MRAO');
                return rAnchor(r);
            },
            morphFrame(ex, alloc, takeBytes, p, center, excluded = [], allIds = null) {
                const w = Writer();
                w.tag('MRFR'); wPointMap(w, p); w.v3(center); w.strList(excluded);
                w.u8(allIds ? 1 : 0); if (allIds) w.strList(allIds);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_frame, w.finish()));
                r.expectTag('MRFO');
                return rFrame(r);
            },
            morphRegion(ex, alloc, takeBytes, p, ids, transform = {}, allIds = null) {
                const w = Writer();
                w.tag('MRRG'); wPointMap(w, p); w.strList(ids);
                w.u8((transform?.center ? 1 : 0) | (transform?.referenceFrame ? 2 : 0));
                w.v3(transform?.center || [0, 0, 0]);
                w.v3(transform?.axis || [0, 0, 1]);
                w.f64(transform?.angle ?? 0);
                w.v3(transform?.position || [0, 0, 0]);
                w.v3(transform?.scale || [1, 1, 1]);
                w.u8(allIds ? 1 : 0); if (allIds) w.strList(allIds);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_region, w.finish()));
                r.expectTag('MRRO');
                return rRegion(r);
            },
            morphFit(ex, alloc, takeBytes, p, target, ids) {
                const w = Writer();
                w.tag('MRFT'); wPointMap(w, p); wPointMap(w, target); w.strList(ids);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_fit, w.finish()));
                r.expectTag('MRF1');
                const center = r.v3();
                const rotation = [r.f64(), r.f64(), r.f64(), r.f64()];
                const translation = r.v3();
                const error = r.f64();
                return { center, rotation, translation, error };
            },
            morphCapture(ex, alloc, takeBytes, reference, target, q) {
                const w = Writer();
                w.tag('MRCP'); wRef(w, reference); wPointMap(w, target); w.f64(q);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_capture, w.finish()));
                r.expectTag('MRCO');
                return rKey(r);
            },
            morphAdapt(ex, alloc, takeBytes, model, next) {
                const w = Writer();
                w.tag('MRAD'); wModel(w, model); wRef(w, next);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_adapt, w.finish()));
                r.expectTag('MRDO');
                const mc = r.u32(), out = new Array(mc);
                for (let i = 0; i < mc; i++) {
                    const kc = r.u32(), ks = new Array(kc);
                    for (let j = 0; j < kc; j++) ks[j] = rKey(r);
                    out[i] = ks;
                }
                return out;
            },
            morphAdaptPolygon(ex, alloc, takeBytes, beforeModel, beforeIds, positions, indices) {
                const w = Writer();
                w.tag('MRAP'); wModel(w, beforeModel); w.strList(beforeIds || []);
                const payload = w.finish();
                const posArr = positions instanceof Float32Array ? positions : Float32Array.from(positions || []);
                const idxArr = indices instanceof Uint32Array ? indices : Uint32Array.from(indices || []);
                const pIn = alloc(payload);
                const pPos = posArr.byteLength ? alloc(posArr) : 0;
                const pIdx = idxArr.byteLength ? alloc(idxArr) : 0;
                let bytes;
                try {
                    bytes = takeBytes(ex.frame_wasm_morph_adapt_polygon(
                        pIn, payload.byteLength >>> 0,
                        pPos, (posArr.length / 3) >>> 0,
                        pIdx, idxArr.length >>> 0
                    ));
                } finally {
                    ex.frame_wasm_free(pIn);
                    if (pPos) ex.frame_wasm_free(pPos);
                    if (pIdx) ex.frame_wasm_free(pIdx);
                }
                const r = Reader(bytes);
                r.expectTag('MRPO');
                const vertexIds = r.strList();
                const nextReference = rRef(r);
                const mc = r.u32(), morphs = new Array(mc);
                for (let i = 0; i < mc; i++) {
                    const directDeltas = r.u8() !== 0;
                    const dc = r.u32(), deltas = new Array(dc);
                    for (let j = 0; j < dc; j++) deltas[j] = [r.str(), r.v3()];
                    const kc = r.u32(), keys = new Array(kc);
                    for (let j = 0; j < kc; j++) keys[j] = rKey(r);
                    morphs[i] = { directDeltas, deltas, keys };
                }
                return { vertexIds, nextReference, morphs };
            },
            morphEvaluate(ex, alloc, takeBytes, model, values = null) {
                const w = Writer();
                w.tag('MREV'); wModel(w, model);
                const hasV = values !== null && values !== undefined;
                w.u8(hasV ? 1 : 0);
                if (hasV) { w.u32(values.length); for (let i = 0; i < values.length; i++) w.f64(values[i]); }
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_evaluate, w.finish()));
                r.expectTag('MREO');
                return rPointMap(r);
            },
            morphInverse(ex, alloc, takeBytes, model, targets, options = {}) {
                const w = Writer();
                w.tag('MRIN'); wModel(w, model);
                const ts = targets || [];
                w.u32(ts.length);
                for (const t of ts) { w.str(t.id); w.v3(t.position); w.f64(t.weight ?? 1); }
                w.f64(options.tolerance ?? 0.05);
                w.f64(options.damping ?? 1e-5);
                w.u32((options.iterations ?? 32) >>> 0);
                w.u8(options.restart === false ? 0 : 1);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_inverse, w.finish()));
                r.expectTag('MRIO');
                const vc = r.u32(), values = new Array(vc);
                for (let i = 0; i < vc; i++) values[i] = r.f64();
                const iterations = r.u32(), error = r.f64(), converged = r.u8() !== 0, active = r.u32();
                const hasRestarts = r.u8() !== 0, restarts = r.u32();
                const out = { values, iterations, error, converged, active };
                if (hasRestarts) out.restarts = restarts;
                return out;
            },
            morphPoseTracks(ex, alloc, takeBytes, reference, channel) {
                const w = Writer();
                w.tag('MRPT'); wRef(w, reference); wChannel(w, channel);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_pose_tracks, w.finish()));
                r.expectTag('MRTO');
                const tc = r.u32(), tracks = new Map();
                const rdOpt3 = () => {
                    const m = r.u8(), a = r.f64(), b = r.f64(), c = r.f64();
                    return [(m & 1) ? a : null, (m & 2) ? b : null, (m & 4) ? c : null];
                };
                for (let i = 0; i < tc; i++) {
                    const path = r.str(), base = r.v3(), kc = r.u32(), keys = new Map();
                    for (let j = 0; j < kc; j++) {
                        const frame = r.i32(), v = r.v3(), ac = r.u8(), axes = new Array(ac);
                        for (let a = 0; a < ac; a++) axes[a] = r.u8();
                        const fl = r.u8();
                        const tin = rdOpt3(), tout = rdOpt3(), hin = rdOpt3(), hout = rdOpt3();
                        keys.set(frame, {
                            v, axes,
                            interp: (fl & 1) ? 'soft' : 'hard',
                            modes: [(fl & 2) ? 'soft' : 'hard', (fl & 4) ? 'soft' : 'hard', (fl & 8) ? 'soft' : 'hard'],
                            auto: [!!(fl & 16), !!(fl & 32), !!(fl & 64)],
                            tin, tout, hin, hout,
                        });
                    }
                    tracks.set(path, { kind: 'vector3', dimensions: 3, base, min: null, max: null, keys });
                }
                const affected = new Set(r.strList());
                return { tracks, affected };
            },
            morphBakeSkeleton(ex, alloc, takeBytes, input) {
                const w = Writer(8192);
                w.tag('MRSK');
                w.f64(input?.units ?? 1000);
                const nodes = input?.nodes || [];
                w.u32(nodes.length);
                for (const nd of nodes) {
                    w.i32(nd?.parent ?? -1);
                    const hasMat = !!(nd?.matrix && nd.matrix.length === 16);
                    w.u8(hasMat ? 1 : 0);
                    w.v3(nd?.t || [0, 0, 0]);
                    const r = nd?.r || [0, 0, 0, 1];
                    w.f64(r[0] ?? 0); w.f64(r[1] ?? 0); w.f64(r[2] ?? 0); w.f64(r[3] ?? 1);
                    w.v3(nd?.s || [1, 1, 1]);
                    if (hasMat) for (let k = 0; k < 16; k++) w.f64(nd.matrix[k]);
                }
                const skin = input?.skin || {};
                const joints = skin.joints || [], ibms = skin.inverseBindMatrices || [];
                w.u32(joints.length);
                for (let i = 0; i < joints.length; i++) w.i32(joints[i]);
                w.u32(ibms.length);
                for (let i = 0; i < ibms.length; i++) {
                    const m = ibms[i] || ID16;
                    for (let k = 0; k < 16; k++) w.f64(m[k]);
                }
                const anim = input?.animation || null;
                w.u8(anim ? 1 : 0);
                if (anim) {
                    const sps = anim.samplers || [];
                    w.u32(sps.length);
                    for (const sp of sps) {
                        if (!sp) { w.u8(0); w.u32(3); w.u32(0); w.u32(0); continue; }
                        w.u8(sp.interpolation === 'STEP' ? 1 : sp.interpolation === 'CUBICSPLINE' ? 2 : 0);
                        w.u32((sp.comps ?? 3) >>> 0);
                        const ts = sp.times || [], vs = sp.values || [];
                        w.u32(ts.length); for (let j = 0; j < ts.length; j++) w.f64(ts[j]);
                        w.u32(vs.length); for (let j = 0; j < vs.length; j++) w.f64(vs[j]);
                    }
                    const chs = (anim.channels || []).filter(c => c && (c.path === 'translation' || c.path === 'rotation' || c.path === 'scale'));
                    w.u32(chs.length);
                    for (const ch of chs) {
                        w.i32(ch.node ?? -1);
                        w.i32(ch.sampler ?? -1);
                        w.u8(ch.path === 'rotation' ? 1 : ch.path === 'scale' ? 2 : 0);
                    }
                }
                w.i32(input?.meshNodeIndex ?? -1);
                const ss = input?.sourceSkin;
                const svc = ss?.positions ? Math.floor(ss.positions.length / 3) : 0;
                w.u8(svc > 0 ? 1 : 0);
                if (svc > 0) {
                    w.u32(svc);
                    for (let i = 0; i < svc * 3; i++) w.f32(ss.positions[i]);
                    for (let i = 0; i < svc * 4; i++) w.u16(ss.joints[i] ?? 0);
                    for (let i = 0; i < svc * 4; i++) w.f32(ss.weights[i] ?? 0);
                }
                w.u8(input?.isSpline ? 1 : 0);
                const tIds = input.targetVertexIds, tPts = input.targetPositions || [], flat = ArrayBuffer.isView(tPts);
                const tvc = flat ? tPts.length / 3 : tPts.length;
                if (!Number.isInteger(tvc) || tIds && tIds.length !== tvc) throw Error('Inconsistent skeleton target');
                w.u32(tvc);
                for (let i = 0; i < tvc; i++) {
                    w.str(tIds ? tIds[i] : String(i));
                    if (flat) { w.f64(tPts[3*i]); w.f64(tPts[3*i+1]); w.f64(tPts[3*i+2]); } else w.v3(tPts[i]);
                }
                const tSegs = input?.targetSegments || [];
                w.u32(tSegs.length);
                for (const sg of tSegs) {
                    w.str(sg.id); w.u32(sg.aIdx >>> 0); w.u32(sg.bIdx >>> 0);
                    w.v3(sg.ha || [0, 0, 0]); w.v3(sg.hb || [0, 0, 0]);
                }
                const st = input?.sampleTimes || [];
                w.u32(st.length);
                for (let i = 0; i < st.length; i++) w.f64(st[i]);
                const s = input.sampling;
                if (s) {
                    w.f64(s.duration); w.f64(s.fps ?? 60); w.f64(s.samples ?? 0);
                    w.f64(s.frameStart ?? 0); w.f64(s.frameEnd ?? -1); w.u8(s.keyframes ? 1 : 0);
                }
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_bake_skeleton, w.finish()));
                r.expectTag('MRSO');
                const pc = r.u32(), poses = new Array(pc);
                for (let i = 0; i < pc; i++) {
                    const dc = r.u32(), ds = new Array(dc);
                    for (let j = 0; j < dc; j++) ds[j] = [r.str(), r.v3()];
                    poses[i] = ds;
                }
                if (!s) return poses;
                const frames = Array.from({length:r.u32()}, () => r.f64());
                for (let i = 0; i < frames.length; i++) for (let n = r.u8(); n; n--) {
                    const k = r.u32(); s.putKey?.(i, frames[k], i === k ? 100 : 0);
                }
                return {poses, frames};
            },
            morphPlan(ex, alloc, takeBytes, opts = {}) {
                const w = Writer(2048); w.tag('MRPL');
                const sub = opts.subOp === 'keys' ? 1 : opts.subOp === 'regions' ? 2 : 0;
                w.u32(sub);
                const wRawReg = rg => {
                    w.strList(rg?.controls || []); w.v3(rg?.center || [0, 0, 0]); w.v3(rg?.axis || [0, 0, 0]);
                    w.f64(typeof rg?.angle === 'number' ? rg.angle : NaN);
                    const hp = rg?.position !== undefined, hs = rg?.scale !== undefined, rf = rg?.referenceFrame === true;
                    w.u8((hp ? 1 : 0) | (hs ? 2 : 0) | (rf ? 4 : 0));
                    if (hp) w.v3(rg.position); if (hs) w.v3(rg.scale);
                };
                if (sub === 1) {
                    const ks = opts.keys || []; w.u32(ks.length); for (const k of ks) wKey(w, k);
                    const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_plan_v1, w.finish()));
                    r.expectTag('MRPX'); const status = r.u32(); r.u32(); r.u32(); return { status, error: r.str() };
                }
                if (sub === 2) {
                    const rs = opts.regions || []; w.u32(rs.length); for (const rg of rs) wRawReg(rg);
                    const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_plan_v1, w.finish()));
                    r.expectTag('MRPX'); const status = r.u32(); r.u32(); r.u32(); return { status, error: r.str() };
                }
                const snap = opts.snapshot || {};
                w.u8((snap.exists ? 1 : 0) | (snap.isSpline ? 2 : 0));
                w.u8(snap.mode === 'Solve' ? 0 : snap.mode === 'Edit' ? 2 : 1);
                w.str(snap.activeId || '');
                const poses = snap.poses || []; w.u32(poses.length);
                for (const p of poses) { w.str(p.id || ''); w.str(p.name || ''); w.f64(+(p.min ?? 0)); w.f64(+(p.max ?? 1)); w.f64(+(p.weight ?? 0)); }
                const actMap = { create: 0, add: 1, capture: 2, mode: 3, set: 4, solve: 5, key: 6, options: 7, inspect: 8, remove: 9 };
                w.u32((actMap[opts.action] ?? 99) >>> 0);
                const rfl = (opts.supportedOwner !== false ? 1 : 0) | (opts.hasMode ? 2 : 0) | (opts.hasName ? 4 : 0) | (opts.hasPoseToken ? 8 : 0) |
                    (opts.hasMin ? 16 : 0) | (opts.hasMax ? 32 : 0) | (opts.hasInterp ? 64 : 0) | (opts.hasNativeCurves ? 128 : 0) | (opts.nativeCurves ? 256 : 0) |
                    (opts.hasRegions ? 512 : 0) | (opts.hasDeltas ? 1024 : 0) | (opts.hasGroups ? 2048 : 0) | (opts.validKeys ? 4096 : 0) | (opts.points ? 8192 : 0);
                w.u32(rfl >>> 0);
                w.u8(opts.reqMode === 'Solve' ? 0 : opts.reqMode === 'Edit' ? 2 : opts.reqMode === 'Modelling' ? 1 : 99);
                w.u8(opts.interp === 'Linear' ? 0 : opts.interp === 'Arc' ? 1 : opts.interp === 'Spline' ? 2 : 99);
                if (opts.hasName) w.str(opts.name || '');
                if (opts.hasPoseToken) w.str(opts.poseToken || '');
                if (opts.hasMin) w.f64(+opts.min); if (opts.hasMax) w.f64(+opts.max);
                const vEnt = opts.values ? Object.entries(opts.values) : [];
                w.u32(vEnt.length); for (const [k, v] of vEnt) { w.str(k); w.f64(typeof v === 'number' ? v : NaN); }
                if (opts.hasDeltas) { const ds = opts.deltas || []; w.u32(ds.length); for (const d of ds) { w.str(d[0]); w.v3(d[1]); } }
                if (opts.hasRegions) { const rs = opts.regions || []; w.u32(rs.length); for (const rg of rs) wRawReg(rg); }
                if (opts.hasGroups) {
                    const gs = opts.groups || []; w.u32(gs.length);
                    for (const g of gs) { w.strList(g.controls || []); w.str(g.axes?.[0] ?? ''); w.str(g.axes?.[1] ?? ''); w.str(g.axes?.[2] ?? ''); const hc = g.center !== undefined; w.u8(hc ? 1 : 0); if (hc) w.v3(g.center); }
                }
                if (opts.validKeys) w.strList(opts.validKeys);
                if (opts.points) wPointMap(w, opts.points);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_plan_v1, w.finish()));
                r.expectTag('MRPX');
                const status = r.u32(), sessionOp = r.u32(), resolvedPoseIdx = r.u32(), error = r.str();
                const resolvedMin = r.f64(), resolvedMax = r.f64(), wc = r.u32(), resolvedWeights = [];
                for (let i = 0; i < wc; i++) resolvedWeights.push([r.u32(), r.f64()]);
                return { status, sessionOp, resolvedPoseIdx, error, resolvedMin, resolvedMax, resolvedWeights };
            },
            morphSyncTracks(ex, alloc, takeBytes, model, poseIdx, tracks) {
                const w = Writer(4096); w.tag('MRST');
                wModel(w, model); w.u32(poseIdx >>> 0);
                const list = tracks instanceof Map ? [...tracks.entries()] : (tracks || []);
                w.u32(list.length);
                for (const [path, tr] of list) {
                    w.str(path); w.v3(Array.isArray(tr?.base) ? tr.base : [0, 0, 0]);
                    const ks = tr?.keys instanceof Map ? [...tr.keys.entries()].sort((a, b) => a[0] - b[0]) : [];
                    w.u32(ks.length);
                    for (const [fr, k] of ks) {
                        w.i32(Math.round(fr)); w.v3(Array.isArray(k?.v) ? k.v : [k?.v ?? 0, 0, 0]);
                        const ax = Array.isArray(k?.axes) ? k.axes : [0, 1, 2];
                        w.u8(ax.length); for (let a = 0; a < ax.length; a++) w.u8(ax[a] & 0xff);
                        const fl = (k?.interp === 'soft' ? 1 : 0) | ((k?.modes?.[0] ?? k?.interp) === 'soft' ? 2 : 0) | ((k?.modes?.[1] ?? k?.interp) === 'soft' ? 4 : 0) | ((k?.modes?.[2] ?? k?.interp) === 'soft' ? 8 : 0) |
                            (k?.auto?.[0] ? 16 : 0) | (k?.auto?.[1] ? 32 : 0) | (k?.auto?.[2] ? 64 : 0);
                        w.u16(fl);
                        const rdM = arr => { let m = 0; const vs = []; for (let a = 0; a < 3; a++) { const x = Array.isArray(arr) ? arr[a] : null; if (x != null && Number.isFinite(+x)) { m |= (1 << a); vs.push(+x); } } return [m, vs]; };
                        const [mTi, vTi] = rdM(k?.tin), [mTo, vTo] = rdM(k?.tout), [mHi, vHi] = rdM(k?.hin), [mHo, vHo] = rdM(k?.hout);
                        w.u8(mTi); w.u8(mTo); w.u8(mHi); w.u8(mHo);
                        for (const v of vTi) w.f64(v); for (const v of vTo) w.f64(v); for (const v of vHi) w.f64(v); for (const v of vHo) w.f64(v);
                    }
                }
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_sync_tracks_v1, w.finish()));
                r.expectTag('MRSX');
                const kc = r.u32(), keys = new Array(kc); for (let i = 0; i < kc; i++) keys[i] = rKey(r);
                const mc = r.u32(), curveMeta = {};
                const rOpt3 = () => { const m = r.u8(), a = r.f64(), b = r.f64(), c = r.f64(); return [(m & 1) ? a : null, (m & 2) ? b : null, (m & 4) ? c : null]; };
                for (let i = 0; i < mc; i++) {
                    const path = r.str(), ekc = r.u32(), rows = new Array(ekc);
                    for (let j = 0; j < ekc; j++) {
                        const fr = r.i32(), fl = r.u16(), fd = {};
                        if (fl & 1) { const ac = r.u8(), ax = new Array(ac); for (let a = 0; a < ac; a++) ax[a] = r.u8(); fd.axes = ax; }
                        if (fl & 2) fd.interp = (fl & 4) ? 'soft' : 'hard';
                        if (fl & 8) fd.modes = [(fl & 16) ? 'soft' : 'hard', (fl & 32) ? 'soft' : 'hard', (fl & 64) ? 'soft' : 'hard'];
                        if (fl & 128) fd.auto = [!!(fl & 256), !!(fl & 512), !!(fl & 1024)];
                        if (fl & 2048) fd.tin = rOpt3(); if (fl & 4096) fd.tout = rOpt3(); if (fl & 8192) fd.hin = rOpt3(); if (fl & 16384) fd.hout = rOpt3();
                        rows[j] = [fr, fd];
                    }
                    curveMeta[path] = rows;
                }
                return { keys, curveMeta };
            },
            morphSkeletonPlan(ex, alloc, takeBytes, opts = {}) {
                const w = Writer(512); w.tag('MRKP');
                w.u32((opts.poseCount ?? 0) >>> 0);
                w.u32(((opts.clearExisting ? 1 : 0) | (opts.keyframes ? 2 : 0)) >>> 0);
                w.f64(+(opts.currentTimelineTotal ?? 120));
                w.str(opts.clipPrefix || 'Anim');
                const fs = opts.frames || []; w.u32(fs.length); for (let i = 0; i < fs.length; i++) w.f64(+fs[i]);
                w.strList(opts.existingNames || []);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_morph_skeleton_plan_v1, w.finish()));
                r.expectTag('MRKX');
                const status = r.u32(), error = r.str(), nextTimelineTotal = r.f64(), poseNames = r.strList();
                const tc = r.u32(), tentKeys = new Array(tc);
                for (let i = 0; i < tc; i++) tentKeys[i] = { poseIndex: r.u32(), frame: r.f64(), valuePct: r.f64() };
                return { status, error, nextTimelineTotal, poseNames, tentKeys };
            },
            animBatchEncode(ex, alloc, takeBytes, batch) {
                const trs = batch?.tracks || [];
                const w = Writer(256 + trs.length * 128);
                const wKey64 = k => {
                    const hTo = k.tout != null, hHo = k.hout != null, hTi = k.tin != null, hHi = k.hin != null;
                    w.f64(+k.frame); w.f64(+k.value); w.f64(hTo ? +k.tout : 0); w.f64(hHo ? +k.hout : 0); w.f64(hTi ? +k.tin : 0); w.f64(hHi ? +k.hin : 0);
                    w.u8(typeof k.mode === 'number' ? k.mode : (k.mode === 'soft' ? 1 : k.mode === 'step' ? 2 : 0));
                    w.u8(k.auto ? 1 : 0); w.u8(hTo ? 1 : 0); w.u8(hHo ? 1 : 0); w.u8(hTi ? 1 : 0); w.u8(hHi ? 1 : 0); w.u8(0); w.u8(0); w.f64(0);
                };
                w.tag('ANBP'); w.u32(0); w.u32(0); w.u32(trs.length);
                w.f64(+(batch.beforeEndFrame ?? 120)); w.f64(+(batch.afterEndFrame ?? 120));
                for (const tr of trs) {
                    const hb = new Uint8Array(16), hex = String(tr.owner || '').replace(/^mat:/, '');
                    for (let i = 0; i < 16 && i * 2 + 1 < hex.length; i++) hb[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16) || 0;
                    w.raw(hb); w.u8(tr.domain ? 1 : 0); w.u8((tr.dims ?? 1) & 0xff); w.u8((tr.trackKind ?? 0) & 0xff); w.u8(0); w.str(tr.path || '');
                    const bk = tr.beforeKeys || [[], [], []], ak = tr.afterKeys || [[], [], []];
                    for (let a = 0; a < 3; a++) w.u32(bk[a]?.length || 0);
                    for (let a = 0; a < 3; a++) w.u32(ak[a]?.length || 0);
                    for (let a = 0; a < 3; a++) { for (const k of bk[a] || []) wKey64(k); for (const k of ak[a] || []) wKey64(k); }
                }
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_anim_batch_v1, w.finish()));
                r.expectTag('ANBO');
                const status = r.u32(), chargedBytes = r.u64(), blobLen = r.u32(), blob = r.sub(blobLen).slice();
                return { status, chargedBytes, blob };
            },
            animBatchReplay(ex, alloc, takeBytes, blob, inverse = false) {
                const w = Writer(16 + blob.byteLength);
                w.tag('ANBP'); w.u32(1); w.u32(inverse ? 1 : 0); w.u32(blob.byteLength >>> 0); w.raw(blob);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_anim_batch_v1, w.finish()));
                r.expectTag('ANBO');
                const status = r.u32(), chargedBytes = r.u64(), endFrame = r.f64(), tc = r.u32(), tracks = [];
                for (let i = 0; i < tc; i++) {
                    const gb = r.sub(16); let hex = ''; for (let b = 0; b < 16; b++) hex += gb[b].toString(16).padStart(2, '0');
                    const domain = r.u8(), dims = r.u8(), trackKind = r.u8(); r.u8(); const path = r.str();
                    const kc = [r.u32(), r.u32(), r.u32()], axes = [[], [], []];
                    for (let a = 0; a < 3; a++) {
                        for (let j = 0; j < kc[a]; j++) {
                            const frame = r.f64(), value = r.f64(), tout = r.f64(), hout = r.f64(), tin = r.f64(), hin = r.f64();
                            const m = r.u8(), auto = r.u8() !== 0, hTo = r.u8() !== 0, hHo = r.u8() !== 0, hTi = r.u8() !== 0, hHi = r.u8() !== 0;
                            r.u8(); r.u8(); r.f64();
                            axes[a].push({ frame, value, mode: m === 1 ? 'soft' : m === 2 ? 'step' : 'hard', auto,
                                tout: hTo ? tout : null, hout: hHo ? hout : null, tin: hTi ? tin : null, hin: hHi ? hin : null });
                        }
                    }
                    tracks.push({ owner: domain ? ('mat:' + hex) : hex, domain, dims, trackKind, path, axes });
                }
                return { status, chargedBytes, endFrame, tracks };
            },
            animTimedGraph(ex, alloc, takeBytes, opts = {}) {
                const ID16 = [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
                const modeCode = opts.mode === 'trajectory' ? 1 : opts.mode === 'cameraLock' ? 2 : 0;
                const compactNodes = modeCode === 2;
                const nds = opts.nodes || [], reqs = opts.requestedSlots || [], trs = opts.tracks || [];
                let keyTotal = 0; for (const tr of trs) keyTotal += tr.keys?.length || 0;
                const w = Writer(128 + nds.length * (compactNodes ? 16 : 208) + reqs.length * 4 + trs.length * 16 + keyTotal * 64);
                const wM12 = m => { for (const idx of [0,1,2,4,5,6,8,9,10,12,13,14]) w.f64(m[idx]); };
                w.tag('ANTG'); w.u32(modeCode); w.u32(nds.length); w.u32(reqs.length); w.u32(trs.length);
                w.u32((opts.sampleCount ?? 32) >>> 0);
                w.u32(((opts.morphEditActive ? 1 : 0) | (opts.hasSampleFrame ? 2 : 0) | (compactNodes ? 4 : 0)) >>> 0);
                w.u32((opts.cameraSlot ?? 0xffffffff) >>> 0);
                w.f64(+(opts.timeSecOrFrame ?? 0)); w.f64(+(opts.fps ?? 60)); w.f64(+(opts.startFrame ?? 0)); w.f64(+(opts.endFrame ?? 120));
                for (let i = 0; i < nds.length; i++) {
                    const nd = nds[i];
                    w.u32((nd.parent ?? 0xffffffff) >>> 0); w.u32((nd.targetSlot ?? 0xffffffff) >>> 0); w.u32((nd.flags ?? 0) >>> 0); w.u32(0);
                    if (!compactNodes) { wM12(nd.localMm || ID16); wM12(nd.pivotMm || ID16); }
                }
                for (let i = 0; i < reqs.length; i++) w.u32(reqs[i] >>> 0);
                if (reqs.length & 1) w.u32(0);
                for (const tr of trs) {
                    const ks = tr.keys || [];
                    w.u32(tr.nodeSlot >>> 0); w.u8(tr.psrAxis & 0xff); w.u8((tr.kind ?? 0) & 0xff); w.u8(0); w.u8(0); w.u32(ks.length); w.u32(0);
                    for (const k of ks) {
                        const hTo = k.tout != null, hHo = k.hout != null, hTi = k.tin != null, hHi = k.hin != null;
                        w.f64(+k.frame); w.f64(+k.value); w.f64(hTo ? +k.tout : 0); w.f64(hHo ? +k.hout : 0); w.f64(hTi ? +k.tin : 0); w.f64(hHi ? +k.hin : 0);
                        w.u8(typeof k.mode === 'number' ? k.mode : (k.mode === 'soft' ? 1 : k.mode === 'step' ? 2 : 0));
                        w.u8(k.auto ? 1 : 0); w.u8(hTo ? 1 : 0); w.u8(hHo ? 1 : 0); w.u8(hTi ? 1 : 0); w.u8(hHi ? 1 : 0); w.u8(0); w.u8(0); w.f64(0);
                    }
                }
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_anim_timed_graph_v1, w.finish()));
                r.expectTag('ANTO');
                const status = r.u32(), error = r.str(); r.pad8();
                if (status !== 0) return { status, error };
                if (modeCode === 0) {
                    const evaluatedFrame = r.f64(), wc = r.u32(); r.u32();
                    const worlds = new Array(wc);
                    for (let i = 0; i < wc; i++) { const m = new Float64Array(16); for (let k = 0; k < 16; k++) m[k] = r.f64(); worlds[i] = m; }
                    return { status, error, evaluatedFrame, worlds };
                }
                if (modeCode === 1) {
                    const hasSample = r.u32() !== 0, sc = r.u32(), kc = r.u32(); r.u32();
                    const sampleLocal = r.v3(), sampleWorld = r.v3();
                    const samples = new Array(sc); for (let i = 0; i < sc; i++) samples[i] = r.v3();
                    const keys = new Array(kc);
                    for (let i = 0; i < kc; i++) keys[i] = { frame: r.f64(), position: r.v3(), world: r.v3(), in: r.v3(), out: r.v3() };
                    return { status, error, hasSample, sampleLocal, sampleWorld, samples, keys };
                }
                const cameraOwned = r.u32() !== 0, dc = r.u32(), driverSlots = new Array(dc);
                for (let i = 0; i < dc; i++) driverSlots[i] = r.u32();
                return { status, error, cameraOwned, driverSlots };
            },
            physicsPlan(ex, alloc, takeBytes, op, opts = {}) {
                const opCode = { configure: 0, setMasses: 1, step: 2, validate: 3 }[op] ?? 0;
                const w = Writer(512);
                const v3ok = v => Array.isArray(v) && v.length === 3 && v.every(x => typeof x === 'number');
                const wCol = c => {
                    const kind = c?.type === 'capsule' ? 1 : c?.type === 'sphere' ? 0 : 99;
                    w.u8(kind);
                    if (kind === 1) { w.v3(v3ok(c.a) ? c.a : [NaN, NaN, NaN]); w.v3(v3ok(c.b) ? c.b : [NaN, NaN, NaN]); }
                    else { w.v3(v3ok(c?.center) ? c.center : [NaN, NaN, NaN]); w.v3([0, 0, 0]); }
                    w.f64(typeof c?.radius === 'number' ? c.radius : NaN);
                };
                const wCfg = cfg => {
                    w.u32(Number.isInteger(cfg?.version) ? cfg.version >>> 0 : 0);
                    const hgy = cfg?.groundY !== null && cfg?.groundY !== undefined;
                    w.u8((cfg?.enabled === true ? 1 : 0) | (hgy ? 2 : 0));
                    w.f64(cfg?.defaultMass === undefined ? 0 : (typeof cfg.defaultMass === 'number' ? cfg.defaultMass : NaN));
                    const g = Array.isArray(cfg?.gravity) && cfg.gravity.length === 3 ? cfg.gravity : [0, -9810, 0];
                    w.f64(typeof g[0] === 'number' ? g[0] : NaN); w.f64(typeof g[1] === 'number' ? g[1] : NaN); w.f64(typeof g[2] === 'number' ? g[2] : NaN);
                    w.f64(cfg?.damping === undefined ? 0.04 : (typeof cfg.damping === 'number' ? cfg.damping : NaN));
                    w.f64(cfg?.stiffness === undefined ? 0.9 : (typeof cfg.stiffness === 'number' ? cfg.stiffness : NaN));
                    w.f64(cfg?.bendStiffness === undefined ? 0.25 : (typeof cfg.bendStiffness === 'number' ? cfg.bendStiffness : NaN));
                    w.f64(cfg?.followStiffness === undefined ? 0 : (typeof cfg.followStiffness === 'number' ? cfg.followStiffness : NaN));
                    const sub = cfg?.substeps === undefined ? 4 : cfg.substeps;
                    w.u32(Number.isInteger(sub) && sub >= 1 && sub <= 0xffffffff ? sub >>> 0 : 0);
                    w.f64(hgy ? (typeof cfg.groundY === 'number' ? cfg.groundY : NaN) : 0);
                    const cols = Array.isArray(cfg?.colliders) ? cfg.colliders : [];
                    w.u32(cols.length); for (const c of cols) wCol(c);
                    const ms = cfg?.masses && typeof cfg.masses === 'object' && !Array.isArray(cfg.masses) ? Object.entries(cfg.masses) : [];
                    w.u32(ms.length); for (const [k, v] of ms) { w.str(k); w.f64(typeof v === 'number' ? v : NaN); }
                };
                const rCfg = r => {
                    const version = r.u32(), fl = r.u8(), defaultMass = r.f64(), gravity = r.v3();
                    const damping = r.f64(), stiffness = r.f64(), bendStiffness = r.f64(), followStiffness = r.f64();
                    const substeps = r.u32(), groundYMm = r.f64(), cc = r.u32(), colliders = [];
                    for (let i = 0; i < cc; i++) {
                        const k = r.u8(), a = r.v3(), b = r.v3(), radius = r.f64();
                        colliders.push(k === 1 ? { type: 'capsule', a, b, radius } : { type: 'sphere', center: a, radius });
                    }
                    const mc = r.u32(), masses = {};
                    for (let i = 0; i < mc; i++) { const k = r.str(); masses[k] = r.f64(); }
                    return { version, enabled: (fl & 1) !== 0, defaultMass, gravity, damping, stiffness, bendStiffness, followStiffness,
                        substeps, groundY: (fl & 2) ? groundYMm : null, colliders, masses };
                };
                w.tag('PHPL'); w.u32(opCode);
                if (opCode === 0) {
                    const hasBefore = !!opts.before;
                    w.u32((hasBefore ? 1 : 0) | (opts.hasSplineCage !== false ? 2 : 0));
                    if (hasBefore) wCfg(opts.before);
                    const p = opts.patch || {};
                    const pm = (p.remove ? 1 : 0) | (p.enabled !== undefined ? 2 : 0) | (p.enabled ? 4 : 0) | (p.defaultMass !== undefined ? 8 : 0) |
                        (p.gravity !== undefined ? 16 : 0) | (p.damping !== undefined ? 32 : 0) | (p.stiffness !== undefined ? 64 : 0) |
                        (p.bendStiffness !== undefined ? 128 : 0) | (p.followStiffness !== undefined ? 256 : 0) | (p.substeps !== undefined ? 512 : 0) |
                        (p.groundY !== undefined ? 1024 : 0) | (p.groundY === null ? 2048 : 0) | (p.colliders !== undefined ? 4096 : 0);
                    w.u32(pm >>> 0);
                    if (p.defaultMass !== undefined) w.f64(typeof p.defaultMass === 'number' ? p.defaultMass : NaN);
                    if (p.gravity !== undefined) w.v3(v3ok(p.gravity) ? p.gravity : [NaN, NaN, NaN]);
                    if (p.damping !== undefined) w.f64(typeof p.damping === 'number' ? p.damping : NaN);
                    if (p.stiffness !== undefined) w.f64(typeof p.stiffness === 'number' ? p.stiffness : NaN);
                    if (p.bendStiffness !== undefined) w.f64(typeof p.bendStiffness === 'number' ? p.bendStiffness : NaN);
                    if (p.followStiffness !== undefined) w.f64(typeof p.followStiffness === 'number' ? p.followStiffness : NaN);
                    if (p.substeps !== undefined) w.f64(typeof p.substeps === 'number' ? p.substeps : NaN);
                    if (p.groundY !== undefined && p.groundY !== null) w.f64(typeof p.groundY === 'number' ? p.groundY : NaN);
                    if (p.colliders !== undefined) { const cs = Array.isArray(p.colliders) ? p.colliders : []; w.u32(cs.length); for (const c of cs) wCol(c); }
                    const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_physics_plan_v1, w.finish()));
                    r.expectTag('PHPX');
                    const status = r.u32(), removed = r.u8() !== 0, error = r.str();
                    return { status, removed, error, next: status === 0 && !removed ? rCfg(r) : null };
                }
                if (opCode === 1) {
                    const hasBefore = !!opts.before, hasDM = opts.defaultMass !== undefined;
                    w.u32((hasBefore ? 1 : 0) | (opts.replace ? 2 : 0) | (hasDM ? 4 : 0));
                    if (hasBefore) wCfg(opts.before);
                    w.strList(opts.cageVertIds || []);
                    if (hasDM) w.f64(typeof opts.defaultMass === 'number' ? opts.defaultMass : NaN);
                    const ms = opts.masses ? Object.entries(opts.masses) : [];
                    w.u32(ms.length); for (const [k, v] of ms) { w.str(k); w.f64(typeof v === 'number' ? v : NaN); }
                    const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_physics_plan_v1, w.finish()));
                    r.expectTag('PHPX');
                    const status = r.u32(), dynamicCount = r.u32(), pinnedCount = r.u32(), error = r.str();
                    return { status, dynamicCount, pinnedCount, error, next: status === 0 ? rCfg(r) : null };
                }
                if (opCode === 2) {
                    w.u32(opts.enabled ? 1 : 0);
                    w.u64(opts.currentSimStep ?? 0); w.f64(+(opts.steps ?? 1)); w.f64(+(opts.dt ?? (1 / 60)));
                    const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_physics_plan_v1, w.finish()));
                    r.expectTag('PHPX');
                    return { status: r.u32(), steps: r.u64(), dt: r.f64(), error: r.str() };
                }
                w.u32(0); wCfg(opts.config || {});
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_physics_plan_v1, w.finish()));
                r.expectTag('PHPX');
                return { status: r.u32(), error: r.str() };
            },
            hashValidatePlan(ex, alloc, takeBytes, opts = {}) {
                const wG = (w, h) => {
                    const b = new Uint8Array(16);
                    if (typeof h === 'string' && h.length === 32) {
                        for (let i = 0; i < 16; i++) b[i] = parseInt(h.slice(i * 2, i * 2 + 2), 16) || 0;
                    }
                    w.raw(b);
                };
                const rG = r => { const b = r.sub(16); let s = ''; for (let i = 0; i < 16; i++) s += b[i].toString(16).padStart(2, '0'); return s; };
                const wM12 = (w, m) => { for (let i = 0; i < 12; i++) w.f64(+(m?.[i] ?? (i === 0 || i === 4 || i === 8 ? 1 : 0))); };
                const objs = opts.objects || [], precs = opts.pluginRecords || [], mats = opts.materialIds || [], assets = opts.assetIds || [], tags = opts.tagIds || [];
                const w = Writer(128 + objs.length * 160 + precs.length * 24 + (mats.length + assets.length + tags.length) * 16);
                const g = opts.global || {};
                const gf = (g.hasSchemaVersion !== false ? 1 : 0) | (g.hasGlobalParams ? 2 : 0) | (g.globalParamsUnsupported ? 4 : 0) |
                    (g.materialsListValid !== false ? 8 : 0) | (g.docStringOrAbsent !== false ? 16 : 0) | (g.hasUnits ? 32 : 0) | (g.unitsUnsupported ? 64 : 0);
                w.tag('HVP1'); w.u32(gf >>> 0); w.u32((g.schemaVersion ?? 1) >>> 0);
                w.i64(g.globalParamsVersion ?? 1); w.f64(+(g.frame ?? 0)); w.f64(+(g.total ?? 120)); w.f64(+(g.maxLightIntensity ?? Infinity));
                w.u8(Math.min((g.unitLen ?? 0) >>> 0, 255)); w.u8((g.unit0 ?? 2) & 0xff); w.u8((g.unit1 ?? 2) & 0xff); w.u8(0);
                w.u32(objs.length); w.u32(precs.length); w.u32(mats.length); w.u32(assets.length); w.u32(tags.length);
                for (const o of objs) {
                    wG(w, o.id); wG(w, o.parent);
                    w.u8((o.rawType ?? 1) & 0xff); w.u8((o.flags ?? 3) & 0xff); w.u16((o.bits ?? 0) & 0xffff);
                    w.u8((o.badLengths ?? 0) & 0xff); w.u8(Math.min((o.lightCount ?? 0) >>> 0, 255)); w.u16(0);
                    w.u32((o.pluginRecStart ?? 0) >>> 0); w.u32((o.pluginRecCount ?? 0) >>> 0);
                    if (o.bits & 8) wM12(w, o.matrix);
                    if (o.bits & 16) wM12(w, o.pivot);
                    if (o.bits & 32) wM12(w, o.projection);
                    if (o.bits & 64) { w.f64(+(o.light?.[0] ?? 0)); w.f64(+(o.light?.[1] ?? 0)); w.f64(+(o.light?.[2] ?? 0)); }
                }
                for (const pr of precs) { wG(w, pr.key); const pt = pr.type; w.u8(Number.isInteger(pt) && pt >= 0 && pt <= 255 ? pt : 255); w.u8(pr.valuesFinite !== false ? 1 : 0); }
                for (const id of mats) wG(w, id);
                for (const id of assets) wG(w, id);
                for (const id of tags) wG(w, id);
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_hash_validate_plan_v1, w.finish()));
                r.expectTag('HVPR');
                const status = r.u32(), failedObjectIndex = r.u32(), error = r.str();
                const rtLen = r.u32(), resolvedTypes = new Uint8Array(r.sub(rtLen));
                const ic = r.u32(), ignoredFeatures = [];
                for (let i = 0; i < ic; i++) ignoredFeatures.push({ owner: rG(r), kind: r.u8(), code: r.u8(), extra: r.u32() });
                return { status, failedObjectIndex, error, resolvedTypes, ignoredFeatures };
            },
            hashIndexVersion(ex, alloc, takeBytes, records) {
                const list = records instanceof Map ? [...records.entries()] : (records || []);
                const w = Writer(16 + list.length * 64);
                const wG = h => { const b = new Uint8Array(16); if (typeof h === 'string' && h.length === 32) for (let i = 0; i < 16; i++) b[i] = parseInt(h.slice(i * 2, i * 2 + 2), 16) || 0; w.raw(b); };
                w.tag('HID0'); w.u32(list.length);
                for (const [id, sig] of list) { wG(id); w.str(sig); }
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_hash_index_diff_v1(0, p, n), w.finish()));
                r.expectTag('HIDV');
                return r.str();
            },
            hashIndexDiff(ex, alloc, takeBytes, beforeRecs, beforeOwners, afterRecs, afterOwners) {
                const bR = beforeRecs instanceof Map ? [...beforeRecs.entries()] : (beforeRecs || []);
                const aR = afterRecs instanceof Map ? [...afterRecs.entries()] : (afterRecs || []);
                const bO = Array.isArray(beforeOwners) ? beforeOwners : [...(beforeOwners || [])], aO = Array.isArray(afterOwners) ? afterOwners : [...(afterOwners || [])];
                const w = Writer(32 + (bR.length + aR.length) * 64 + (bO.length + aO.length) * 16);
                const wG = h => { const b = new Uint8Array(16); if (typeof h === 'string' && h.length === 32) for (let i = 0; i < 16; i++) b[i] = parseInt(h.slice(i * 2, i * 2 + 2), 16) || 0; w.raw(b); };
                const rG = r => { const b = r.sub(16); let s = ''; for (let i = 0; i < 16; i++) s += b[i].toString(16).padStart(2, '0'); return s; };
                w.tag('HID1'); w.u32(bR.length); w.u32(bO.length); w.u32(aR.length); w.u32(aO.length);
                for (const [id, sig] of bR) { wG(id); w.str(sig); }
                for (const id of bO) wG(id);
                for (const [id, sig] of aR) { wG(id); w.str(sig); }
                for (const id of aO) wG(id);
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_hash_index_diff_v1(1, p, n), w.finish()));
                r.expectTag('HIDR');
                const cnt = r.u32(), rows = new Array(cnt);
                const acts = ['added', 'removed', 'modified', 'record'];
                for (let i = 0; i < cnt; i++) rows[i] = { id: rG(r), action: acts[r.u8()] || 'modified', globalFieldIdx: r.u8(), fieldMask: r.u32() };
                return rows;
            },
            exportSubsetPlan(ex, alloc, takeBytes, opts = {}) {
                const nodes = opts.nodes || [], extraRefs = opts.extraRefs || [], reqSlots = opts.requestedSlots || [];
                const objAuthors = opts.objectAuthors || [];
                const w = Writer(64 + nodes.length * 44 + (extraRefs.length + reqSlots.length) * 4);
                const wG = h => { const b = new Uint8Array(16); if (typeof h === 'string' && h.length === 32) for (let i = 0; i < 16; i++) b[i] = parseInt(h.slice(i * 2, i * 2 + 2), 16) || 0; w.raw(b); };
                const wEnv = env => {
                    const recs = env?.records || []; w.u32(recs.length);
                    for (const rec of recs) {
                        w.str(rec.id || '');
                        const refs = rec.refs || []; w.u32(refs.length);
                        for (const rf of refs) {
                            const hasRec = (rf.kind === undefined || rf.kind === 'record') && ((rf.id !== undefined && rf.id !== null) || (rf.recordId !== undefined && rf.recordId !== null));
                            w.u8((rf.unresolved ? 1 : 0) | (hasRec ? 2 : 0));
                            w.str(rf.owner || '');
                            if (hasRec) w.str(rf.id ?? rf.recordId);
                        }
                    }
                };
                w.tag('ESP1'); w.u32(nodes.length); w.u32(extraRefs.length); w.u32(reqSlots.length);
                w.u32(opts.rootAuthor ? 1 : 0); w.u32(objAuthors.length);
                for (const nd of nodes) {
                    wG(nd.id);
                    w.u32((nd.parent ?? 0xffffffff) >>> 0); w.u32((nd.instanceSource ?? 0xffffffff) >>> 0);
                    w.u32((nd.targetRef ?? 0xffffffff) >>> 0); w.u32((nd.clonerTarget ?? 0xffffffff) >>> 0);
                    w.u32((nd.flags ?? 0) >>> 0); w.u32((nd.extraRefOffset ?? 0) >>> 0); w.u32((nd.extraRefCount ?? 0) >>> 0);
                }
                for (const x of extraRefs) w.u32(x >>> 0);
                for (const x of reqSlots) w.u32(x >>> 0);
                if (opts.rootAuthor) {
                    wEnv(opts.rootAuthor);
                    const ret = opts.rootAuthor.retired || [];
                    w.u32(ret.length); for (const id of ret) w.str(id);
                }
                for (const oa of objAuthors) { w.u32(oa.slot >>> 0); wEnv(oa.envelope); }
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_export_subset_plan_v1, w.finish()));
                r.expectTag('ESPR');
                const status = r.u32(), error = r.str();
                const kc = r.u32(), vc = r.u32(), pc = r.u32(), ic = r.u32(), rc = r.u32(), tc = r.u32();
                const keptSlots = [], visitOrder = [], promotedRoots = [], inheritMatFor = [], keptRootAuthorRecordIds = [], keptRootRetiredIds = [];
                for (let i = 0; i < kc; i++) keptSlots.push(r.u32());
                for (let i = 0; i < vc; i++) visitOrder.push(r.u32());
                for (let i = 0; i < pc; i++) promotedRoots.push(r.u32());
                for (let i = 0; i < ic; i++) inheritMatFor.push(r.u32());
                for (let i = 0; i < rc; i++) keptRootAuthorRecordIds.push(r.str());
                for (let i = 0; i < tc; i++) keptRootRetiredIds.push(r.str());
                return { status, error, keptSlots, visitOrder, promotedRoots, inheritMatFor, keptRootAuthorRecordIds, keptRootRetiredIds };
            },
            shareEncode(ex, alloc, takeBytes, rawBytes, baseUrl = 'https://mozg4d.github.io/frame/') {
                const raw = rawBytes instanceof Uint8Array ? rawBytes : new Uint8Array(rawBytes);
                const w = Writer(32 + baseUrl.length + raw.byteLength);
                w.tag('SHRE'); w.str(baseUrl); w.u32(raw.byteLength); w.raw(raw);
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_share_link_v1(0, p, n), w.finish()));
                r.expectTag('SHRO');
                return { status: r.u32(), error: r.str(), url: r.str() };
            },
            shareDecode(ex, alloc, takeBytes, token, mode = 0) {
                const s = String(token ?? '');
                const w = Writer(16 + s.length);
                w.tag('SHRD'); w.u8(mode & 0xff); w.str(s);
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_share_link_v1(1, p, n), w.finish()));
                r.expectTag('SHRO');
                const status = r.u32(), error = r.str(), len = r.u32();
                return { status, error, bytes: len ? r.sub(len).slice() : new Uint8Array(0) };
            },
            filePolicy(ex, alloc, takeBytes, op, opts = {}) {
                const opMap = { normalizePath: 0, isModelExt: 1, dependencyDigest: 2, checkCycles: 3, validateExport: 4, validateExportRead: 5, validateFileRequest: 6, evaluateSync: 7 };
                const code = typeof op === 'number' ? op : (opMap[op] ?? 99);
                const w = Writer(256); w.tag('FPL1');
                if (code === 0) { w.u8(opts.allowUp ? 1 : 0); w.str(opts.rel ?? ''); }
                else if (code === 1) { w.str(opts.filename ?? ''); }
                else if (code === 2) { const ps = opts.pairs || []; w.u32(ps.length); for (const [k, v] of ps) { w.str(k); w.str(v); } }
                else if (code === 3) { const es = opts.edges || []; w.u32((opts.nodeCount ?? 0) >>> 0); w.u32(es.length); for (const [u, v] of es) { w.u32(u >>> 0); w.u32(v >>> 0); } }
                else if (code === 4) { w.str(opts.format ?? 'hash'); w.str(opts.filename ?? ''); w.u32(((opts.hasIds ? 1 : 0) | (opts.strictMaterials ? 2 : 0) | (opts.allowNonHashPartExport ? 4 : 0)) >>> 0); w.u32((opts.materialWarningCount ?? 0) >>> 0); }
                else if (code === 5) { w.u64(opts.totalBytes ?? 0); w.i64(opts.offset ?? 0); w.i64(opts.length ?? 0); }
                else if (code === 6) { w.str(opts.action ?? ''); }
                else if (code === 7) { w.u32(((opts.bound ? 1 : 0) | (opts.localDirty ? 2 : 0) | (opts.externalDirty ? 4 : 0) | (opts.isReload ? 8 : 0)) >>> 0); w.str(opts.openBaseVer ?? ''); w.str(opts.diskVer ?? ''); w.str(opts.reqBaseVer ?? ''); w.str(opts.reqDiskVer ?? ''); }
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_file_policy_v1(code, p, n), w.finish()));
                r.expectTag('FPLR');
                const status = r.u32(), error = r.str();
                if (code === 0) return { status, error, normalized: r.str() };
                if (code === 2) return { status, error, digest: r.str() };
                if (code === 5) return { status, error, end: r.u64() };
                if (code === 7) { const nextState = r.u8(), fl = r.u8(); return { status, error, nextState, shouldReload: (fl & 1) !== 0, isConflict: (fl & 2) !== 0 }; }
                return { status, error };
            },
            playerAssets(ex, alloc, takeBytes, records) {
                const list = records || [];
                const w = Writer(64 + list.length * 64);
                w.tag('PLAS'); w.u32(list.length);
                for (const rec of list) {
                    w.str(rec.name ?? '');
                    w.f64(typeof rec.version === 'number' ? rec.version : NaN);
                    const fv = rec.fvBytes instanceof Uint8Array ? rec.fvBytes : new Uint8Array(0);
                    w.u32(fv.byteLength); w.raw(fv);
                }
                const r = Reader(callBytes(ex, alloc, takeBytes, ex.frame_wasm_player_assets_v1, w.finish()));
                r.expectTag('PLAR');
                const status = r.u32(), error = r.str(), fl = r.u8();
                const resources = r.strList(), plugins = r.strList(), stock = r.strList();
                return { status, error, needCar: (fl & 1) !== 0, needHuman: (fl & 2) !== 0, resources, plugins, stock };
            },
            docSession(ex, alloc, takeBytes, op, opts = {}) {
                const code = op >>> 0;
                const w = Writer(128);
                if (code === 0) {
                    const s = typeof opts === 'string' ? opts : String(opts?.text ?? '');
                    w.tag('DS00'); w.u32(s.length);
                    for (let i = 0; i < s.length; i++) w.u16(s.charCodeAt(i));
                } else if (code === 1) {
                    w.tag('DS01'); w.u32(opts.subOp >>> 0); w.str(opts.a ?? ''); w.str(opts.b ?? '');
                } else if (code === 2) {
                    const fl = (opts.childOpen ? 1 : 0) | (opts.portReady ? 2 : 0) | (opts.sealed ? 4 : 0) |
                               (opts.acknowledged ? 8 : 0) | (opts.invalid ? 16 : 0) | (opts.mode === 'replace' ? 32 : 0) |
                               (opts.ackOk ? 64 : 0);
                    w.tag('DS02'); w.u8(opts.action >>> 0); w.u8(fl); w.u16(0);
                    w.u32(opts.activeSealId >>> 0); w.u32(opts.nextSealId >>> 0); w.u32(opts.reqSealId >>> 0);
                    w.str(opts.expectedEpoch ?? ''); w.str(opts.ackVer ?? ''); w.str(opts.liveVer ?? ''); w.str(opts.liveEpochOrReason ?? '');
                } else if (code === 3) {
                    const spans = opts.spans || [];
                    w.tag('DS03'); w.u32(opts.remoteOffset >>> 0); w.u32(opts.remoteRemoved >>> 0); w.u32(opts.remoteInserted >>> 0);
                    w.u32(spans.length);
                    for (const sp of spans) { w.u32(sp.offset >>> 0); w.u32(sp.removedLen >>> 0); w.u32(sp.insertedLen >>> 0); }
                } else throw new Error('Unsupported docSession op: ' + code);
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_doc_session_v1(code, p, n), w.finish()));
                if (code === 0) { r.expectTag('DSR0'); return r.u32() !== 0; }
                if (code === 1) {
                    r.expectTag('DSR1');
                    if ((opts.subOp >>> 0) === 0) { const ok = r.u32() !== 0; const revision = Number(r.u64()); const epoch = r.str(); return { ok, epoch, revision }; }
                    return r.u32() !== 0;
                }
                if (code === 2) {
                    r.expectTag('DSR2');
                    const status = r.u32(), fl = r.u8(); r.u8(); r.u8(); r.u8();
                    const sealId = r.u32(), activeSealId = r.u32(), nextSealId = r.u32();
                    const expectedEpoch = r.str(), ackVersion = r.str(), invalidReason = r.str();
                    return { status, childOpen: (fl & 1) !== 0, portReady: (fl & 2) !== 0, sealed: (fl & 4) !== 0,
                             acknowledged: (fl & 8) !== 0, invalid: (fl & 16) !== 0, mode: (fl & 32) ? 'replace' : 'save',
                             sealId, activeSealId, nextSealId, expectedEpoch, ackVersion, invalidReason };
                }
                r.expectTag('DSR3');
                const keptCount = r.u32(), remoteOffset = r.u32(), remoteRemoved = r.u32(), remoteInserted = r.u32();
                const kept = new Array(keptCount);
                for (let i = 0; i < keptCount; i++) kept[i] = { offset: r.u32(), removedLen: r.u32(), insertedLen: r.u32() };
                return { kept, remote: { offset: remoteOffset, removedLen: remoteRemoved, insertedLen: remoteInserted } };
            },
            pluginContract(ex, alloc, takeBytes, op, fvBytes) {
                const u8 = fvBytes instanceof Uint8Array ? fvBytes : new Uint8Array(fvBytes || 0);
                return callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_plugin_contract_v1(op >>> 0, p, n), u8);
            },
            sceneControl(ex, alloc, takeBytes, op, opts = {}) {
                const code = op >>> 0;
                if (code === 0) {
                    const w = Writer(64);
                    w.tag('SC00'); w.u8(opts.hasId ? 1 : 0); w.u8(0); w.u16(0); w.str(opts.op ?? ''); w.str(opts.action ?? '');
                    const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_scene_control_v1(0, p, n), w.finish()));
                    r.expectTag('SCR0'); return { status: r.u32(), error: r.str() };
                }
                if (code === 1) {
                    const fv = opts.fvBytes instanceof Uint8Array ? opts.fvBytes : new Uint8Array(0);
                    const w = Writer(16 + fv.byteLength);
                    w.tag('SC01'); w.u8(opts.isPatch ? 1 : 0); w.u8(0); w.u8(0); w.u8(0); w.u32(fv.byteLength); w.raw(fv);
                    return callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_scene_control_v1(1, p, n), w.finish());
                }
                if (code === 2) {
                    const modes = { auto: 0, overlay: 1, window: 2 };
                    const anchors = { 'top-left': 0, 'top-center': 1, 'top-right': 2, 'center-left': 3, center: 4, 'center-right': 5, 'bottom-left': 6, 'bottom-center': 7, 'bottom-right': 8, stretch: 9 };
                    const cfg = opts.cfg || opts;
                    const fl = (typeof cfg.x === 'number' ? 1 : 0) | (typeof cfg.y === 'number' ? 2 : 0) |
                               (typeof cfg.right === 'number' ? 4 : 0) | (typeof cfg.bottom === 'number' ? 8 : 0) |
                               (cfg.width === 'auto' ? 16 : 0) | (cfg.height === 'auto' ? 32 : 0) |
                               (typeof cfg.minWidth === 'number' ? 64 : 0) | (typeof cfg.minHeight === 'number' ? 128 : 0);
                    const fl2 = (typeof cfg.maxWidth === 'number' ? 1 : 0) | (typeof cfg.maxHeight === 'number' ? 2 : 0);
                    const w = Writer(128);
                    w.tag('SC02'); w.u8(Object.hasOwn(modes, cfg.mode) ? modes[cfg.mode] : 0);
                    w.u8(Object.hasOwn(anchors, cfg.anchor || 'top-left') ? anchors[cfg.anchor || 'top-left'] : 0); w.u8(fl); w.u8(fl2);
                    w.f64(typeof cfg.x === 'number' ? cfg.x : 0); w.f64(typeof cfg.y === 'number' ? cfg.y : 0);
                    w.f64(typeof cfg.right === 'number' ? cfg.right : 0); w.f64(typeof cfg.bottom === 'number' ? cfg.bottom : 0);
                    w.f64(typeof cfg.width === 'number' ? cfg.width : 0); w.f64(typeof cfg.height === 'number' ? cfg.height : 0);
                    w.f64(typeof cfg.minWidth === 'number' ? cfg.minWidth : 0); w.f64(typeof cfg.minHeight === 'number' ? cfg.minHeight : 0);
                    w.f64(typeof cfg.maxWidth === 'number' ? cfg.maxWidth : 0); w.f64(typeof cfg.maxHeight === 'number' ? cfg.maxHeight : 0);
                    w.f64(opts.vpW ?? 0); w.f64(opts.vpH ?? 0); w.f64(opts.autoW ?? 0); w.f64(opts.autoH ?? 0);
                    const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_scene_control_v1(2, p, n), w.finish()));
                    r.expectTag('SCR2'); return { x: r.i32(), y: r.i32(), width: r.i32(), height: r.i32() };
                }
                if (code === 3) {
                    const u8 = opts instanceof Uint8Array ? opts : new Uint8Array(opts?.fvBytes || 0);
                    return callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_scene_control_v1(3, p, n), u8);
                }
                if (code === 4) {
                    const sizes = opts.sizes || [];
                    const w = Writer(20 + sizes.length * 8);
                    w.tag('SC04'); w.u64(opts.budget ?? (8 * 1024 * 1024)); w.u32(sizes.length); w.u32(0);
                    for (const sz of sizes) w.u64(sz);
                    const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_scene_control_v1(4, p, n), w.finish()));
                    r.expectTag('SCR4'); return r.u32();
                }
                throw new Error('Unsupported sceneControl op: ' + code);
            },
            fieldDescriptorBatch(ex, alloc, takeBytes, op, opts = {}) {
                const code = op >>> 0;
                if (code === 0) {
                    const rows = Array.isArray(opts) ? opts : (opts.rows || []);
                    const w = Writer(8 + rows.length * 24);
                    w.tag('FD00'); w.u32(rows.length);
                    for (const row of rows) { w.f64(row.minVal ?? 0); w.f64(row.maxVal ?? 0); w.u32(row.flags >>> 0); w.u32(row.valueKind >>> 0); }
                    const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_field_descriptor_batch_v1(0, p, n), w.finish()));
                    r.expectTag('FDR0');
                    const n = r.u32(), out = new Array(n);
                    const availNames = ['available', 'missing-owner', 'ambiguous-owner', 'unsupported-field', 'missing-value', 'invalid-value'];
                    const accNames = ['unsupported', 'read-only', 'read-write'];
                    const phaseNames = ['none', 'current', 'authoring'];
                    for (let i = 0; i < n; i++) {
                        const minVal = r.f64(), maxVal = r.f64();
                        const av = r.u8(), ac = r.u8(), ph = r.u8(), wu = r.u8(), sa = r.u8(), rl = r.u8(), uk = r.u8(), vk = r.u8();
                        const outFlags = r.u32(); r.u32();
                        out[i] = { availability: availNames[av] || 'unsupported-field', access: accNames[ac] || 'read-only',
                                   phase: phaseNames[ph] || 'current', writeUnavailable: wu === 1 ? 'animated-field' : '',
                                   schemaAvailable: sa !== 0, runtimeLoaded: rl !== 0, unitKnown: uk !== 0, valueKind: vk,
                                   hasMin: (outFlags & 1) !== 0, hasMax: (outFlags & 2) !== 0, isInteger: (outFlags & 4) !== 0,
                                   hasRevision: (outFlags & 8) !== 0, emitValue: (outFlags & 16) !== 0, minVal, maxVal };
                    }
                    return out;
                }
                if (code === 1) {
                    const u8 = opts instanceof Uint8Array ? opts : new Uint8Array(opts?.fvBytes || 0);
                    return callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_field_descriptor_batch_v1(1, p, n), u8);
                }
                throw new Error('Unsupported fieldDescriptorBatch op: ' + code);
            },
            viewShading(ex, alloc, op, val = 0, token = '') {
                const code = op >>> 0;
                if (code === 0 || code === 1) {
                    const raw = te.encode(String(token ?? ''));
                    if (!raw.byteLength) return 0xffffffff;
                    const p = alloc(raw);
                    try { return ex.frame_wasm_view_shading_v1(code, 0, p, raw.byteLength) >>> 0; }
                    finally { ex.frame_wasm_free(p); }
                }
                return ex.frame_wasm_view_shading_v1(code, val >>> 0, 0, 0) >>> 0;
            },
            viewCameraMath(ex, op, vals) {
                const arr = vals || [];
                const n = Math.max(arr.length, op === 0 ? 12 : (op === 1 ? 15 : 19));
                const p = ex.frame_wasm_alloc(n * 8);
                if (!p) throw new Error('WASM OOM');
                try {
                    const view = new Float64Array(ex.memory.buffer, p, n);
                    view.fill(0);
                    for (let i = 0; i < arr.length; i++) view[i] = Number(arr[i]);
                    const ok = ex.frame_wasm_view_camera_math_v1(op >>> 0, p, n) >>> 0;
                    if (!ok) return null;
                    const out = new Float64Array(ex.memory.buffer, p, n);
                    return Array.from(out.subarray(0, op === 0 ? 12 : (op === 1 ? 14 : 2)));
                } finally { ex.frame_wasm_free(p); }
            },
            floatingOrigin(ex, op, vals) {
                const code = op >>> 0;
                if (code === 0) return { rebased: ex.frame_wasm_floating_origin_v1(0, 0, 0) === 1 };
                const arr = vals || [];
                const n = Math.max(arr.length, code === 3 ? 9 : 7);
                const p = ex.frame_wasm_alloc(n * 8);
                if (!p) throw new Error('WASM OOM');
                try {
                    const view = new Float64Array(ex.memory.buffer, p, n);
                    view.fill(0);
                    for (let i = 0; i < arr.length; i++) view[i] = Number(arr[i]);
                    const rc = ex.frame_wasm_floating_origin_v1(code, p, n) >>> 0;
                    const out = Array.from(new Float64Array(ex.memory.buffer, p, n));
                    if (code === 3) {
                        return { ok: rc === 1, origin: out.slice(0, 3), radiusMm: out[3], rebases: out[4],
                                 pathTracerOrigin: out.slice(5, 8), pathTracerRebases: out[8] };
                    }
                    return { rebased: rc === 1, delta: out.slice(0, 3), origin: out.slice(3, 6), rebases: out[6] };
                } finally { ex.frame_wasm_free(p); }
            },
            planViewSet(ex, alloc, takeBytes, opts = {}) {
                const open = opts.openDetachedIndices || [];
                const cam = opts.camera || [];
                const w = Writer(96 + open.length * 4 + cam.length * 8);
                w.tag('VSET');
                w.u32(opts.presentMask >>> 0);
                w.u32(opts.ctxFlags >>> 0);
                w.u32(opts.currentIndex >>> 0);
                w.i64(opts.index ?? 0);
                w.u8(opts.boolFlags & 0xff); w.u8(0); w.u8(0); w.u8(0);
                w.u32(open.length);
                w.u32(cam.length);
                for (let i = 0; i < open.length; i++) w.u32(open[i] >>> 0);
                for (let i = 0; i < cam.length; i++) w.f64(Number(cam[i]));
                w.str(opts.shading ?? ''); w.str(opts.mode ?? ''); w.str(opts.coordinates ?? ''); w.str(opts.focus ?? '');
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_plan_view_set_v1(p, n), w.finish()));
                r.expectTag('VSOU');
                const status = r.u32(), applyMask = r.u32(), targetIndex = r.u32(), shadingHash = r.u32(), shadingSaved = r.u32();
                const modeCode = r.u8(), coordsCode = r.u8(), camActiveIndex = r.u8(); r.u8();
                const outFlags = r.u32();
                const camHashShadings = [r.u8(), r.u8(), r.u8(), r.u8()];
                const error = r.str();
                return { status, applyMask, targetIndex, shadingHash, shadingSaved, modeCode, coordsCode, camActiveIndex,
                         targetDetached: (outFlags & 1) !== 0, single: (outFlags & 2) !== 0,
                         finalSnap: (outFlags & 4) !== 0, finalQuantize: (outFlags & 8) !== 0,
                         finalPivot: (outFlags & 16) !== 0, finalUv: (outFlags & 32) !== 0,
                         applyCamToMain: (outFlags & 64) !== 0, camSingle: (outFlags & 128) !== 0,
                         camHashShadings, error };
            },
            renderSettings(ex, op, inVals, outLen = 8) {
                const inp = inVals || [];
                const pIn = ex.frame_wasm_alloc(Math.max(1, inp.length) * 8);
                const pOut = ex.frame_wasm_alloc(Math.max(1, outLen) * 8);
                if (!pIn || !pOut) { if (pIn) ex.frame_wasm_free(pIn); if (pOut) ex.frame_wasm_free(pOut); throw new Error('WASM OOM'); }
                try {
                    const iv = new Float64Array(ex.memory.buffer, pIn, inp.length);
                    for (let i = 0; i < inp.length; i++) iv[i] = Number(inp[i]);
                    const status = ex.frame_wasm_render_settings_v1(op >>> 0, pIn, inp.length, pOut, outLen) >>> 0;
                    const out = Array.from(new Float64Array(ex.memory.buffer, pOut, outLen));
                    return { status, values: out };
                } finally { ex.frame_wasm_free(pIn); ex.frame_wasm_free(pOut); }
            },
            diagnosticsView(ex, alloc, takeBytes, kind, opts = {}) {
                if (kind === 'DNRM') {
                    const indices = opts.indices || new Uint32Array(0);
                    const req = opts.corners || [];
                    const parts = opts.parts || [];
                    let totalBytes = 20 + indices.length * 4 + req.length * 4;
                    for (const pt of parts) totalBytes += 12 + pt.renderIndices.length * 4 + pt.normalRecords.length * 4;
                    const w = Writer(totalBytes);
                    w.tag('DNRM'); w.u32(opts.totalNormals >>> 0); w.u32(indices.length); w.u32(req.length); w.u32(parts.length);
                    w.raw(new Uint8Array(indices.buffer, indices.byteOffset, indices.byteLength));
                    for (let i = 0; i < req.length; i++) w.u32(req[i] >>> 0);
                    for (const pt of parts) {
                        w.u32(pt.cornerStart >>> 0); w.u32(pt.cornerCount >>> 0); w.u32(pt.normalCount >>> 0);
                        w.raw(new Uint8Array(pt.renderIndices.buffer, pt.renderIndices.byteOffset, pt.cornerCount * 4));
                        w.raw(new Uint8Array(pt.normalRecords.buffer, pt.normalRecords.byteOffset, pt.normalCount * 8));
                    }
                    const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_diagnostics_view_v1(p, n), w.finish()));
                    r.expectTag('DNRO');
                    const status = r.u32(), records = r.u32(), corners = r.u32(), invalidAliases = r.u32(),
                          logicalVertexMismatches = r.u32(), invalidNormals = r.u32(), sc = r.u32();
                    const samples = new Array(sc);
                    for (let i = 0; i < sc; i++) {
                        samples[i] = { corner: r.u32(), vertex: r.u32(), normal: [r.f32(), r.f32(), r.f32()] };
                    }
                    return { status, records, corners, invalidAliases, logicalVertexMismatches, invalidNormals, samples, error: r.str() };
                }
                if (kind === 'DPIX') {
                    const rgba = opts.rgba || [];
                    const w = Writer(12 + rgba.length * 32);
                    w.tag('DPIX'); w.u8((opts.rendered ? 1 : 0) | (opts.linear ? 2 : 0)); w.u8(0); w.u8(0); w.u8(0);
                    w.u32(rgba.length);
                    for (const c of rgba) { w.f64(c[0] ?? 0); w.f64(c[1] ?? 0); w.f64(c[2] ?? 0); w.f64(c[3] ?? 0); }
                    const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_diagnostics_view_v1(p, n), w.finish()));
                    r.expectTag('DPXO');
                    return { status: r.u32(), count: r.u32(), nonBackgroundPixels: r.u32(), meanLuma: r.f64() };
                }
                if (kind === 'VWIN') {
                    const w = Writer(16);
                    w.tag('VWIN'); w.u32(opts.action >>> 0); w.u32(opts.index >>> 0); w.u32(opts.flags >>> 0);
                    const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_diagnostics_view_v1(p, n), w.finish()));
                    r.expectTag('VWOU');
                    const status = r.u32(), primary = r.u32(), slot = r.u32(), count = r.u32(), views = new Array(count);
                    for (let i = 0; i < count; i++) {
                        const idx = r.u32(), sl = r.u32(), kd = r.u8(), fl = r.u8(); r.u8(); r.u8();
                        views[i] = { index: idx, slot: sl, kind: kd, single: (fl & 1) !== 0, ready: (fl & 2) !== 0,
                                     closing: (fl & 4) !== 0, detached: (fl & 8) !== 0 };
                    }
                    return { status, primary, slot, views, error: r.str() };
                }
                throw new Error('Unsupported diagnosticsView kind: ' + kind);
            },
            reader(bytes) { return Reader(bytes); },
            editorSessionHost(ex, alloc, takeBytes, handle, op, opts = {}, valuesCodec = null) {
                const w = Writer(256);
                const wUtf8 = s => {
                    const str = String(s ?? '');
                    if (!str.isWellFormed()) { w.u32(1); w.raw(new Uint8Array([0xff])); return; }
                    w.str(str);
                };
                if (op === 0) {
                    const d = opts.document || { id: '', epoch: '', revision: 0, ready: true };
                    w.str(d.id ?? ''); w.str(d.epoch ?? ''); w.f64(Number(d.revision ?? 0));
                    w.u8(d.ready === false ? 0 : 1); w.f64(Number(opts.nowMs ?? 0));
                } else if (op === 1) {
                    const rows = opts.owners || [];
                    w.u32(rows.length);
                    for (const o of rows) { w.str(o.hash ?? ''); w.str(o.parentHash ?? o.parent ?? ''); }
                } else if (op === 2) {
                    const fv = valuesCodec.encode(String(opts.text ?? ''));
                    w.u32(fv.byteLength); w.raw(fv);
                } else if (op === 3) {
                    const fv = valuesCodec.encode(opts);
                    w.u32(fv.byteLength); w.raw(fv);
                } else if (op === 4) {
                    const key = opts.keyBytes instanceof Uint8Array ? opts.keyBytes : new Uint8Array(0);
                    w.str(opts.sessionId ?? ''); wUtf8(opts.requestId ?? ''); wUtf8(opts.name ?? '');
                    w.u32(key.byteLength); w.raw(key);
                    w.u8(opts.hasDocument ? 1 : 0); wUtf8(opts.documentPin ?? '');
                    w.u8(opts.hasExpected ? 1 : 0); wUtf8(opts.expectedEpoch ?? ''); w.f64(Number(opts.expectedRevision ?? 0));
                } else if (op === 5) {
                    w.str(opts.sessionId ?? ''); w.str(opts.initialDocumentId ?? '');
                    w.u8(opts.hasExpected ? 1 : 0); w.u8(opts.started ? 1 : 0);
                    wUtf8(opts.expectedEpoch ?? ''); w.f64(Number(opts.expectedRevision ?? 0));
                } else if (op === 6) {
                    const hasPay = opts.hasPayload ? 1 : 0;
                    const fv = hasPay ? valuesCodec.encode(opts.payload) : new Uint8Array(0);
                    w.str(opts.sessionId ?? ''); w.str(opts.requestId ?? '');
                    w.u8(opts.ok ? 1 : 0); w.str(opts.errorCode ?? ''); w.str(opts.errorMessage ?? '');
                    w.u8(opts.errorCompleted ? 1 : 0); w.f64(Number(opts.payloadBytes ?? 0));
                    w.u8(hasPay); w.u32(fv.byteLength); w.raw(fv);
                } else if (op === 7) {
                    const targets = opts.targets || [];
                    w.u8((opts.phase ?? 0) & 3); w.str(opts.name ?? ''); w.str(opts.sessionId ?? '');
                    w.str(opts.requestId ?? ''); w.str(opts.errorCode ?? ''); w.u32(targets.length);
                    for (const t of targets) wUtf8(t);
                } else if (op === 8) {
                    const hasRep = opts.report != null ? 1 : 0;
                    const fv = hasRep && valuesCodec ? valuesCodec.encode(opts.report) : new Uint8Array(0);
                    w.u8(hasRep); w.u32(fv.byteLength); w.raw(fv);
                } else if (op === 9) {
                    const slots = opts.slots || [];
                    w.u32((opts.domainMask ?? 0xffffffff) >>> 0); w.u32((opts.flags ?? 0) >>> 0); w.u32(slots.length >>> 0);
                    for (let i = 0; i < slots.length; i++) w.u32(slots[i] >>> 0);
                } else if (op === 10) {
                    const wGuid = hex => {
                        const b = new Uint8Array(16);
                        if (typeof hex === 'string' && hex.length === 32) {
                            for (let i = 0; i < 16; i++) {
                                const v = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
                                if (!Number.isFinite(v)) { b.fill(0); break; }
                                b[i] = v;
                            }
                        }
                        w.raw(b);
                    };
                    const sm = (opts.sectionMask ?? 0) >>> 0, fl = (opts.flags ?? 0) >>> 0;
                    w.u32(sm); w.u32(fl);
                    if (sm & 1) {
                        const v = opts.view || {};
                        w.u8((v.activeViewIndex ?? 0) & 3); w.u8(v.activeViewSingle === false ? 0 : 1); w.u8((v.savedShadingMode ?? 2) & 0xff);
                        const vs = v.savedViewShadings || [2, 4, 4, 4];
                        for (let i = 0; i < 4; i++) w.u8((vs[i] ?? (i ? 4 : 2)) & 0xff);
                        w.u32(Math.max(1, (v.width ?? 1440) >>> 0)); w.u32(Math.max(1, (v.height ?? 860) >>> 0));
                        const vfl = (v.pivotEdit ? 1 : 0) | (v.snapEnabled ? 2 : 0) | (v.quantizeEnabled ? 4 : 0) | (v.uvProjection ? 8 : 0) | (v.curvesVisible ? 16 : 0) | (v.uvWindowOpen ? 32 : 0);
                        w.u8(vfl); w.u8(v.coordSpace === 'object' ? 1 : 0); w.u8(v.curvesMode === '3d' ? 2 : (v.curvesMode === '2d' ? 1 : 0));
                        const ax = v.curvesAxes || []; w.u32(ax.length >>> 0); for (let i = 0; i < ax.length; i++) w.u32(ax[i] >>> 0);
                        const cam = v.camera || []; w.u32(cam.length >>> 0); for (let i = 0; i < cam.length; i++) w.f64(+cam[i] || 0);
                        if (fl & 4) {
                            const det = v.detachedViews || []; w.u32(det.length >>> 0);
                            for (const dv of det) { w.u32((dv.index ?? 4) >>> 0); w.u8((dv.kind ?? 0) & 3); }
                        }
                    }
                    if (sm & 128) {
                        const s = opts.settings || {};
                        w.u8((s.displayUnit ?? 0) & 0xff); w.u8((s.rescaleUnit ?? 0) & 0xff);
                        const o = s.gpuOrigin || [0, 0, 0]; w.f64(+o[0] || 0); w.f64(+o[1] || 0); w.f64(+o[2] || 0);
                    }
                    if (sm & 16) {
                        const ms = opts.materials || []; w.u32(ms.length >>> 0);
                        for (const m of ms) {
                            wGuid(m.uid); w.str(m.name ?? 'Material'); w.u8(m.isRuntimeExternal ? 2 : 0);
                            const sc = [m.h ?? 0, m.s ?? 0, m.l ?? 50, m.emm ?? 0, m.rough ?? 50, m.metal ?? 0, m.opac ?? 0, m.bump ?? 0,
                                m.alphaCutoff ?? 50, m.aoStrength ?? 100, m.heightBump ?? 0, m.normalY ?? 1, m.ior ?? 1.5, m.sss ?? 0, m.sssRadius ?? 1];
                            for (let i = 0; i < 15; i++) w.f64(+sc[i] || 0);
                            const iv = [m.opacityChannel ?? 4, m.roughChannel ?? 0, m.metalChannel ?? 0, m.aoChannel ?? 0, m.alphaMode ?? 0];
                            for (let i = 0; i < 5; i++) w.u32(iv[i] >>> 0);
                        }
                    }
                    if (sm & (4 | 8)) {
                        const dels = opts.deletedGuids || []; w.u32(dels.length >>> 0); for (const g of dels) wGuid(g);
                        const ups = opts.entities || []; w.u32(ups.length >>> 0);
                        for (const e of ups) {
                            wGuid(e.guid); wGuid(e.parentGuid); w.u8((e.kind ?? 0) & 0xff); w.i32((e.siblingOrder ?? -2147483648) | 0);
                            w.u8((e.flags ?? 33) & 0xff); w.u8(e.folded ? 1 : 0); w.u8(e.hasExplicitPivot ? 1 : 0);
                            w.u32(e.meshIndex == null ? 0xffffffff : (e.meshIndex >>> 0)); w.u32(e.materialId == null ? 0xffffffff : (e.materialId >>> 0));
                            const sp = e.sphere || [0, 0, 0, 1]; for (let i = 0; i < 4; i++) w.f32(+sp[i] || 0);
                            const loc = e.local || [1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0]; for (let i = 0; i < 12; i++) w.f64(+loc[i] || 0);
                            const piv = e.pivot || [1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0]; for (let i = 0; i < 12; i++) w.f64(+piv[i] || 0);
                            w.str(e.name ?? '');
                        }
                    }
                    if (sm & 2) {
                        const sel = opts.selection || {}, ids = sel.guids || [];
                        w.u32(ids.length >>> 0); for (const g of ids) wGuid(g); wGuid(sel.primaryGuid);
                        w.str(sel.mode || 'object'); w.str(sel.scope || 'objects');
                        const comps = sel.components || []; w.u32(comps.length >>> 0); for (const c of comps) w.str(c);
                        w.u8(sel.softEnabled ? 1 : 0); w.f64(Number.isFinite(sel.softRadius) ? +sel.softRadius : 100); w.str(sel.softFalloff || 'cosine');
                        const solo = sel.soloRoots || []; w.u8(sel.soloActive ? 1 : 0); w.u32(solo.length >>> 0); for (const g of solo) wGuid(g);
                    }
                    if (sm & 32) {
                        const tl = opts.animation || {};
                        w.f64(+(tl.fps ?? 60)); w.f64(+(tl.startFrame ?? 0)); w.f64(+(tl.endFrame ?? 180)); w.f64(+(tl.currentFrame ?? 0));
                        w.u8((tl.playing ? 1 : 0) | (tl.loop ? 2 : 0) | (tl.autoKey ? 4 : 0));
                    }
                    if (sm & 64) { w.str(String(opts.docText ?? '')); }
                } else {
                    throw new Error('Unsupported editorSessionHost op: ' + op);
                }
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_doc_session_host_v1(handle >>> 0, op >>> 0, p, n), w.finish()));
                r.expectTag('FDH1');
                const ok = r.u8() !== 0, code = r.str(), message = r.str();
                const out = { ok, code, message };
                if (!ok) return out;
                const rGuid = () => { const b = r.sub(16); let nz = 0, hex = ''; for (let i = 0; i < 16; i++) { nz |= b[i]; hex += b[i].toString(16).padStart(2, '0'); } return nz ? hex : ''; };
                if (op === 2) {
                    const n = r.u32();
                    out.data = n ? valuesCodec.decode(r.sub(n)) : null;
                } else if (op === 4) {
                    out.kind = r.u8(); out.initialDocumentId = r.str(); out.stale = r.u8() !== 0;
                    const hasRec = r.u8() !== 0, n = r.u32();
                    out.receipt = hasRec && n ? valuesCodec.decode(r.sub(n)) : null;
                } else if (op === 6) {
                    out.retained = r.u8() !== 0;
                    const n = r.u32();
                    out.receipt = n ? valuesCodec.decode(r.sub(n)) : null;
                } else if (op === 9) {
                    r.expectTag('FDP1');
                    const dm = r.u32(), entityCount = r.u32(), slotCount = r.u32(), slots = new Array(slotCount);
                    for (let i = 0; i < slotCount; i++) {
                        const slot = r.u32(), guid = rGuid(), local = new Float64Array(12); for (let j = 0; j < 12; j++) local[j] = r.f64();
                        const localMetreAxes = r.u8(), pivot = new Float64Array(12); for (let j = 0; j < 12; j++) pivot[j] = r.f64();
                        const hasExplicitPivot = r.u8() !== 0, folded = r.u8() !== 0, name = r.str();
                        const error = r.u8() ? r.str() : null, hasDesc = r.u8() !== 0, dLen = hasDesc ? r.u32() : 0;
                        const describe = hasDesc && dLen && valuesCodec ? valuesCodec.decode(r.sub(dLen)) : null;
                        slots[i] = { slot, guid, local, localMetreAxes, pivot, hasExplicitPivot, folded, name, error, describe };
                    }
                    out.domainMask = dm; out.entityCount = entityCount; out.slots = slots;
                    if (dm & 16) {
                        const primaryGuid = rGuid(), mode = r.str(), scope = r.str(), cc = r.u32(), components = new Array(cc);
                        for (let i = 0; i < cc; i++) components[i] = r.str();
                        const softEnabled = r.u8() !== 0, softRadius = r.f64(), softFalloff = r.str(), soloActive = r.u8() !== 0, sc = r.u32(), soloRoots = new Array(sc);
                        for (let i = 0; i < sc; i++) soloRoots[i] = rGuid();
                        out.selection = { primaryGuid, mode, scope, components, softEnabled, softRadius, softFalloff, soloActive, soloRoots };
                    }
                    if (dm & 32) {
                        const mc = r.u32(), materials = new Array(mc);
                        for (let i = 0; i < mc; i++) {
                            const uid = rGuid(), name = r.str(), mfl = r.u8(), sc = new Float64Array(15), iv = new Uint32Array(5), ma = new Uint32Array(8), mg = new Array(8);
                            for (let j = 0; j < 15; j++) sc[j] = r.f64();
                            for (let j = 0; j < 5; j++) iv[j] = r.u32();
                            for (let j = 0; j < 8; j++) ma[j] = r.u32();
                            for (let j = 0; j < 8; j++) mg[j] = rGuid();
                            materials[i] = { uid, name, isDefault: (mfl & 1) !== 0, isRuntimeExternal: (mfl & 2) !== 0,
                                h: sc[0], s: sc[1], l: sc[2], emm: sc[3], rough: sc[4], metal: sc[5], opac: sc[6], bump: sc[7],
                                alphaCutoff: sc[8], aoStrength: sc[9], heightBump: sc[10], normalY: sc[11], ior: sc[12], sss: sc[13], sssRadius: sc[14],
                                opacityChannel: iv[0], roughChannel: iv[1], metalChannel: iv[2], aoChannel: iv[3], alphaMode: iv[4], mapAssets: ma, mapGuids: mg };
                        }
                        out.materials = materials;
                    }
                    if (dm & 256) {
                        const fps = r.f64(), startFrame = r.f64(), endFrame = r.f64(), currentFrame = r.f64(), tfl = r.u8();
                        out.animation = { fps, startFrame, endFrame, currentFrame, playing: (tfl & 1) !== 0, loop: (tfl & 2) !== 0, autoKey: (tfl & 4) !== 0 };
                    }
                    if (dm & 512) {
                        const version = r.str(), revision = r.u64(), hasText = r.u8() !== 0, text = hasText ? r.str() : undefined;
                        out.docs = { version, revision, ...(hasText ? { text } : {}) };
                    }
                    if (dm & 16384) {
                        const activeViewIndex = r.u8(), activeViewSingle = r.u8() !== 0, savedShadingMode = r.u8(), savedViewShadings = [r.u8(), r.u8(), r.u8(), r.u8()];
                        const width = r.u32(), height = r.u32(), vfl = r.u8(), coordSpace = r.u8() === 1 ? 'object' : 'world';
                        const cm = r.u8(), curvesMode = cm === 2 ? '3d' : (cm === 1 ? '2d' : 'time'), ac = r.u32(), curvesAxes = new Array(ac);
                        for (let i = 0; i < ac; i++) curvesAxes[i] = r.u32();
                        const cl = r.u32(), camera = new Array(cl); for (let i = 0; i < cl; i++) camera[i] = r.f64();
                        const gpuOrigin = [r.f64(), r.f64(), r.f64()];
                        out.view = { activeViewIndex, activeViewSingle, savedShadingMode, savedViewShadings, width, height,
                            pivotEdit: (vfl & 1) !== 0, snapEnabled: (vfl & 2) !== 0, quantizeEnabled: (vfl & 4) !== 0, uvProjection: (vfl & 8) !== 0,
                            curvesVisible: (vfl & 16) !== 0, uvWindowOpen: (vfl & 32) !== 0, coordSpace, curvesMode, curvesAxes, camera, gpuOrigin };
                    }
                } else if (op === 10) {
                    out.entityCount = r.u32(); out.structureRevision = r.u64(); out.transformRevision = r.u64();
                }
                return out;
            },
            editorSessionHistory(ex, alloc, takeBytes, handle, op, opts = {}) {
                const MAX_U64 = 0xffffffffffffffffn;
                const u64Safe = v => typeof v === 'bigint' ? (v < 0n ? 0n : v) : (!Number.isFinite(v) || v < 0 ? (v === Infinity ? MAX_U64 : 0n) : (v >= 9007199254740991 ? MAX_U64 : BigInt(Math.trunc(v))));
                const w = Writer(128);
                const readLease = r => ({ leaseId: r.u64(), approxBytes: r.u64(), uiBytes: r.u64(), kind: r.u32(), flags: r.u32() });
                const writeLease = (wr, l) => { wr.u64(u64Safe(l.leaseId ?? 0)); wr.u64(u64Safe(l.approxBytes ?? 0)); wr.u64(u64Safe(l.uiBytes ?? 0)); wr.u32((l.kind ?? 0) >>> 0); wr.u32((l.flags ?? 0) >>> 0); };
                const readTransfer = r => {
                    const kind = r.u8(), isUndo = r.u8() !== 0, isRollback = r.u8() !== 0, isRecovery = r.u8() !== 0, isGroup = r.u8() !== 0;
                    const serial = r.u64(), stepIndex = r.u32(), totalSteps = r.u32(), lease = readLease(r), error = r.str(), gc = r.u32(), groupLeases = new Array(gc);
                    for (let i = 0; i < gc; i++) groupLeases[i] = readLease(r);
                    return { kind, isUndo, isRollback, isRecovery, isGroup, serial, stepIndex, totalSteps, lease, error, groupLeases };
                };
                if (op === 0) {
                    w.u64(opts.totalLimit == null ? MAX_U64 : u64Safe(opts.totalLimit));
                    w.u64(opts.uiLimit == null ? MAX_U64 : u64Safe(opts.uiLimit));
                    w.u64(u64Safe(opts.uiSlot ?? 192));
                    w.u64(u64Safe(opts.hysteresisDenom ?? 0));
                    w.u8(opts.exactHostLeaseBytes === false ? 0 : 1);
                } else if (op === 1) { w.u64(u64Safe(opts.reservedBytes ?? 0)); w.u64(u64Safe(opts.externalBytes ?? 0)); }
                else if (op === 2 || op === 7 || op === 8 || op === 14 || op === 19 || op === 20 || op === 21) {}
                else if (op === 3) { w.u32((opts.kind ?? 1) >>> 0); w.u64(u64Safe(opts.approxBytes ?? 0)); w.u64(u64Safe(opts.uiBytes ?? 0)); w.u32((opts.flags ?? 2) >>> 0); w.str(opts.label ?? ''); }
                else if (op === 4) { w.u64(u64Safe(opts.leaseId ?? 0)); w.u64(u64Safe(opts.approxBytes ?? 0)); w.u64(u64Safe(opts.uiBytes ?? 0)); w.u8(opts.flags !== undefined ? 1 : 0); w.u32((opts.flags ?? 0) >>> 0); }
                else if (op === 5) { w.u8(opts.fromUndo === false ? 0 : 1); w.u64(u64Safe(opts.leaseId ?? 0)); }
                else if (op === 6) { w.u64(u64Safe(opts.neededBytes ?? 0)); w.u8(opts.preserveRedo ? 1 : 0); w.u64(u64Safe(opts.pinnedLeaseId ?? 0)); }
                else if (op === 9) { w.u64(u64Safe(opts.firstLeaseId ?? 0)); }
                else if (op === 10) { w.u32((opts.keepUndo ?? 0) >>> 0); w.u32((opts.keepRedo ?? 0) >>> 0); w.u64(u64Safe(opts.externalBytes ?? 0)); w.u64(u64Safe(opts.reservedBytes ?? 0)); }
                else if (op === 11) { w.u8(opts.isUndo === false ? 0 : 1); w.u64(u64Safe(opts.incomingUiBytes ?? 0)); w.u64(u64Safe(opts.fixedBytes ?? 0)); }
                else if (op === 12) { w.u8(opts.isUndo === false ? 0 : 1); }
                else if (op === 13) { w.u8(opts.hostOk === false ? 0 : 1); w.u8(opts.updatedLease ? 1 : 0); if (opts.updatedLease) writeLease(w, opts.updatedLease); w.str(opts.hostError ?? ''); }
                else if (op === 15) { const b = opts.body instanceof Uint8Array ? opts.body : new Uint8Array(0); w.u32((opts.kind ?? 0) >>> 0); w.u32(b.byteLength); w.raw(b); }
                else if (op === 16) { const b = opts.body instanceof Uint8Array ? opts.body : new Uint8Array(0); w.u8(opts.inverse ? 1 : 0); w.u32(b.byteLength); w.raw(b); }
                else if (op === 17) { w.u32((opts.calls ?? 1) >>> 0); w.u64(u64Safe(opts.extraReserve ?? 0)); }
                else if (op === 18) { if (opts.scratchBytes) w.u64(u64Safe(opts.scratchBytes)); }
                else if (op === 22) { w.u8((opts.branchKind ?? 1) & 3); }
                else throw new Error('Unsupported editorSessionHistory op: ' + op);
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_doc_session_history_v1(handle >>> 0, op >>> 0, p, n), w.finish()));
                r.expectTag('FHS1');
                const ok = r.u8() !== 0, code = r.str(), message = r.str(), out = { ok, code, message };
                if (ok) {
                    if (op === 2) {
                        out.undoDepth = r.u64(); out.redoDepth = r.u64(); out.lastUndo = r.str(); out.lastRedo = r.str();
                        out.historyBytes = r.u64(); out.uiBytes = r.u64(); out.totalLimit = r.u64(); out.uiLimit = r.u64();
                        out.lastSerial = r.u64(); out.pendingCount = r.u64(); out.recording = r.u8() !== 0; out.failed = r.u8() !== 0;
                        out.keepRedoUiCount = r.u64(); out.keepRedoUiEntryCount = r.u32();
                    } else if (op === 3) { out.leaseId = r.u64(); }
                    else if (op === 4 || op === 5 || op === 6 || op === 7 || op === 8 || op === 9 || op === 10 || op === 11 || op === 14 || op === 17 || op === 20 || op === 21) { out.value = r.u8() !== 0; }
                    else if (op === 12 || op === 13 || op === 19) { Object.assign(out, readTransfer(r)); }
                    else if (op === 15 || op === 16) { const n = r.u32(); out.bytes = n ? r.sub(n).slice() : new Uint8Array(0); }
                    else if (op === 18) { out.committed = r.u8() !== 0; out.pendingCount = r.u64(); }
                    else if (op === 22) {
                        const cnt = r.u32(), rows = new Array(cnt);
                        for (let i = 0; i < cnt; i++) rows[i] = { leaseId: r.u64(), kind: r.u32(), approxBytes: r.u64(), uiBytes: r.u64(), entrySeq: r.u64() };
                        out.rows = rows;
                    }
                }
                const evCount = r.u32(), evicted = new Array(evCount);
                for (let i = 0; i < evCount; i++) evicted[i] = r.u64();
                out.evicted = evicted;
                return out;
            },
            editorSessionBatch(ex, alloc, takeBytes, handle, op, opts = {}, valuesCodec = null) {
                const readLease = r => ({ leaseId: r.u64(), approxBytes: r.u64(), uiBytes: r.u64(), kind: r.u32(), flags: r.u32() });
                const readTransfer = r => {
                    const kind = r.u8(), isUndo = r.u8() !== 0, isRollback = r.u8() !== 0, isRecovery = r.u8() !== 0, isGroup = r.u8() !== 0;
                    const serial = r.u64(), stepIndex = r.u32(), totalSteps = r.u32(), lease = readLease(r), error = r.str(), gc = r.u32(), groupLeases = new Array(gc);
                    for (let i = 0; i < gc; i++) groupLeases[i] = readLease(r);
                    return { kind, isUndo, isRollback, isRecovery, isGroup, serial, stepIndex, totalSteps, lease, error, groupLeases };
                };
                const readFde1 = r => {
                    r.expectTag('FDE1');
                    const n = r.u32(), items = new Array(n);
                    for (let i = 0; i < n; i++) {
                        const slot = r.u32(), kind = r.u8(), pLen = r.u32();
                        const params = pLen && valuesCodec ? valuesCodec.decode(r.sub(pLen)) : (pLen ? r.sub(pLen).slice() : {});
                        const bLen = r.u32(), blob = bLen ? r.sub(bLen).slice() : new Uint8Array(0);
                        items[i] = { slot, kind, params, blob };
                    }
                    return items;
                };
                const readFdd1 = r => {
                    r.expectTag('FDD1');
                    const dirtyMask = r.u32(), entityCount = r.u32(), dirtySlotOverflow = r.u8() !== 0;
                    r.u8(); r.u8(); r.u8();
                    const revisions = new Array(16);
                    for (let i = 0; i < 16; i++) revisions[i] = r.u64();
                    const dCnt = r.u32(), dirtySlots = new Uint32Array(dCnt);
                    for (let i = 0; i < dCnt; i++) dirtySlots[i] = r.u32();
                    const cCnt = r.u32(), createdSlots = new Uint32Array(cCnt);
                    for (let i = 0; i < cCnt; i++) createdSlots[i] = r.u32();
                    const delCnt = r.u32(), deletedGuids = new Array(delCnt);
                    for (let i = 0; i < delCnt; i++) {
                        const b = r.sub(16);
                        let hex = '';
                        for (let j = 0; j < 16; j++) hex += b[j].toString(16).padStart(2, '0');
                        deletedGuids[i] = hex;
                    }
                    return { dirtyMask, entityCount, dirtySlotOverflow, revisions, dirtySlots, createdSlots, deletedGuids };
                };
                const w = Writer(256);
                if (op === 0) {
                    const fv = valuesCodec.encode(opts.commands ?? []);
                    w.u8(opts.stopOnError === false ? 0 : 1); w.u8(opts.atomic ? 1 : 0); w.u8(opts.hostExecutesSteps === false ? 0 : 1);
                    w.u32(fv.byteLength); w.raw(fv);
                    if (Array.isArray(opts.forceHostNames) && opts.forceHostNames.length) {
                        w.u32(opts.forceHostNames.length >>> 0);
                        for (const nm of opts.forceHostNames) w.str(String(nm));
                    }
                } else if (op === 1) {
                    const rfv = opts.ok ? valuesCodec.encode(opts.result ?? null) : new Uint8Array(0);
                    const efv = !opts.ok && opts.hasErrorReceipt ? valuesCodec.encode(opts.errorReceipt ?? null) : new Uint8Array(0);
                    w.u8(opts.ok ? 1 : 0); w.u32(rfv.byteLength); w.raw(rfv);
                    w.str(opts.errorCode ?? ''); w.str(opts.errorMessage ?? '');
                    w.u8(opts.errorCompleted ? 1 : 0); w.u8(opts.hasErrorReceipt ? 1 : 0);
                    w.u32(efv.byteLength); w.raw(efv);
                } else if (op === 2) { w.u8(opts.hostOk === false ? 0 : 1); w.str(opts.hostError ?? ''); }
                else if (op === 3) {}
                else if (op === 4) {
                    const fv = valuesCodec.encode(opts.commands ?? []);
                    w.u8(opts.atomic ? 1 : 0); w.u32(fv.byteLength); w.raw(fv);
                } else if (op === 5) {
                    w.tag('FDR1');
                    w.u32((opts.execId ?? 0) >>> 0);
                    const reps = Array.isArray(opts.replies) ? opts.replies : [];
                    w.u32(reps.length >>> 0);
                    for (const rep of reps) {
                        w.u32((rep.slot ?? 0) >>> 0);
                        w.u8((rep.kind ?? 1) & 0xff);
                        w.u8(rep.ok ? 1 : 0);
                        w.str(String(rep.errorCode || ''));
                        w.str(String(rep.errorMessage || ''));
                        const hasData = rep.data !== undefined && valuesCodec;
                        const fv = hasData ? valuesCodec.encode(rep.data) : new Uint8Array(0);
                        w.u8(hasData ? 1 : 0); w.u32(fv.byteLength); w.raw(fv);
                        const blob = rep.blob instanceof Uint8Array ? rep.blob : new Uint8Array(0);
                        w.u32(blob.byteLength); w.raw(blob);
                    }
                } else throw new Error('Unsupported editorSessionBatch op: ' + op);
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_doc_session_batch_v1(handle >>> 0, op >>> 0, p, n), w.finish()));
                r.expectTag('FBS1');
                const ok = r.u8() !== 0, code = r.str(), message = r.str(), out = { ok, code, message };
                if (ok) {
                    if (op === 0 || op === 1 || op === 2 || op === 5) {
                        out.kind = r.u8(); out.index = r.u32(); out.name = r.str(); out.hasRefBinding = r.u8() !== 0;
                        out.admission = r.u32(); out.atomic = r.u8() !== 0; out.allOk = r.u8() !== 0; out.reservationFailed = r.u8() !== 0;
                        out.errorCode = r.str(); out.errorMessage = r.str();
                        const fvLen = r.u32();
                        if (out.kind === 1) out.resolvedArgs = fvLen ? valuesCodec.decode(r.sub(fvLen)) : {};
                        else if (out.kind === 3) out.receipt = fvLen ? valuesCodec.decode(r.sub(fvLen)) : null;
                        else if (out.kind === 4) out.requests = fvLen ? readFde1(Reader(r.sub(fvLen))) : [];
                        else if (fvLen) r.sub(fvLen);
                        const hasRb = r.u8() !== 0;
                        if (hasRb) out.rollbackStep = readTransfer(r);
                    } else if (op === 3) { out.value = r.u8() !== 0; }
                    else if (op === 4) { out.valid = r.u8() !== 0; out.error = r.str(); }
                }
                const evCount = r.u32(), evicted = new Array(evCount);
                for (let i = 0; i < evCount; i++) evicted[i] = r.u64();
                out.evicted = evicted;
                if (ok && (op === 0 || op === 1 || op === 2 || op === 5) && out.kind !== 0 && out.kind !== 4 && r.rem() >= 8) {
                    const postLen = r.u32();
                    out.postEffects = postLen ? readFde1(Reader(r.sub(postLen))) : [];
                    const diffLen = r.u32();
                    out.diff = diffLen ? readFdd1(Reader(r.sub(diffLen))) : null;
                }
                return out;
            },
            editorSessionExec(ex, alloc, takeBytes, handle, op, opts = {}, valuesCodec = null) {
                const readFde1 = r => {
                    r.expectTag('FDE1');
                    const n = r.u32(), items = new Array(n);
                    for (let i = 0; i < n; i++) {
                        const slot = r.u32(), kind = r.u8(), pLen = r.u32();
                        const params = pLen && valuesCodec ? valuesCodec.decode(r.sub(pLen)) : (pLen ? r.sub(pLen).slice() : {});
                        const bLen = r.u32(), blob = bLen ? r.sub(bLen).slice() : new Uint8Array(0);
                        items[i] = { slot, kind, params, blob };
                    }
                    return items;
                };
                const readFdd1 = r => {
                    r.expectTag('FDD1');
                    const dirtyMask = r.u32(), entityCount = r.u32(), dirtySlotOverflow = r.u8() !== 0;
                    r.u8(); r.u8(); r.u8();
                    const revisions = new Array(16);
                    for (let i = 0; i < 16; i++) revisions[i] = r.u64();
                    const dCnt = r.u32(), dirtySlots = new Uint32Array(dCnt);
                    for (let i = 0; i < dCnt; i++) dirtySlots[i] = r.u32();
                    const cCnt = r.u32(), createdSlots = new Uint32Array(cCnt);
                    for (let i = 0; i < cCnt; i++) createdSlots[i] = r.u32();
                    const delCnt = r.u32(), deletedGuids = new Array(delCnt);
                    for (let i = 0; i < delCnt; i++) {
                        const b = r.sub(16);
                        let hex = '';
                        for (let j = 0; j < 16; j++) hex += b[j].toString(16).padStart(2, '0');
                        deletedGuids[i] = hex;
                    }
                    return { dirtyMask, entityCount, dirtySlotOverflow, revisions, dirtySlots, createdSlots, deletedGuids };
                };
                const w = Writer(256);
                if (op === 0) {
                    w.str(String(opts.name || ''));
                    const fv = valuesCodec ? valuesCodec.encode(opts.args ?? {}) : new Uint8Array(0);
                    w.u32(fv.byteLength); w.raw(fv);
                } else if (op === 1) {
                    w.tag('FDR1');
                    w.u32((opts.execId ?? 0) >>> 0);
                    const reps = Array.isArray(opts.replies) ? opts.replies : [];
                    w.u32(reps.length >>> 0);
                    for (const rep of reps) {
                        w.u32((rep.slot ?? 0) >>> 0);
                        w.u8((rep.kind ?? 1) & 0xff);
                        w.u8(rep.ok ? 1 : 0);
                        w.str(String(rep.errorCode || ''));
                        w.str(String(rep.errorMessage || ''));
                        const hasData = rep.data !== undefined && valuesCodec;
                        const fv = hasData ? valuesCodec.encode(rep.data) : new Uint8Array(0);
                        w.u8(hasData ? 1 : 0); w.u32(fv.byteLength); w.raw(fv);
                        const blob = rep.blob instanceof Uint8Array ? rep.blob : new Uint8Array(0);
                        w.u32(blob.byteLength); w.raw(blob);
                    }
                } else if (op === 2) {
                    w.u32((opts.execId ?? 0) >>> 0);
                } else throw new Error('Unsupported editorSessionExec op: ' + op);
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_doc_session_exec_v1(handle >>> 0, op >>> 0, p, n), w.finish()));
                r.expectTag('FDS2');
                const status = r.u8(), execId = r.u32();
                if (status === 1) {
                    const reqLen = r.u32();
                    const requests = reqLen ? readFde1(Reader(r.sub(reqLen))) : [];
                    return { status, execId, requests };
                }
                if (status === 2) {
                    const evCount = r.u32(), evicted = new Array(evCount);
                    for (let i = 0; i < evCount; i++) evicted[i] = r.u64();
                    return { status, execId, evicted };
                }
                const ok = r.u8() !== 0, code = r.str(), message = r.str(), hasData = r.u8() !== 0, fvLen = r.u32();
                const data = hasData && fvLen && valuesCodec ? valuesCodec.decode(r.sub(fvLen)) : null;
                const postLen = r.u32();
                const postEffects = postLen ? readFde1(Reader(r.sub(postLen))) : [];
                const diffLen = r.u32();
                const diff = diffLen ? readFdd1(Reader(r.sub(diffLen))) : null;
                const evCount = r.u32(), evicted = new Array(evCount);
                for (let i = 0; i < evCount; i++) evicted[i] = r.u64();
                return { status, execId, ok, code, message, data, postEffects, diff, evicted };
            },
            editorSessionMeshMeta(ex, alloc, takeBytes, handle, op, entries = []) {
                const w = Writer(256);
                if (op === 0) {
                    w.u32(entries.length >>> 0);
                    for (const e of entries) {
                        w.u32(e.meshIndex === undefined || e.meshIndex === null ? 0xffffffff : (e.meshIndex >>> 0));
                        w.f64(Number.isFinite(e.creaseAngleDeg) ? +e.creaseAngleDeg : 44.0);
                        w.u64(BigInt(e.hostHandle ?? 0));
                        w.u64(BigInt(e.provenanceId ?? 0));
                        const lb = e.localBounds || [0, 0, 0, 0, 0, 0];
                        for (let i = 0; i < 6; i++) w.f32(+lb[i] || 0);
                        const sp = e.sphere || [0, 0, 0, 0];
                        for (let i = 0; i < 4; i++) w.f32(+sp[i] || 0);
                        w.u32((e.vertexCount ?? 0) >>> 0);
                        w.u32((e.triCount ?? 0) >>> 0);
                        w.u32((e.cellCount ?? 0) >>> 0);
                        w.u32(((e.flags ?? 0) | 1) >>> 0);
                        w.u32((e.revision ?? 0) >>> 0);
                        w.u32((e.directTriBytes ?? 0) >>> 0);
                        const orig = e.localOrigin;
                        if (orig && (orig[0] || orig[1] || orig[2])) {
                            w.u8(1); w.f64(+orig[0]); w.f64(+orig[1]); w.f64(+orig[2]);
                        } else {
                            w.u8(0);
                        }
                        const pal = e.palette || [];
                        w.u32(pal.length >>> 0);
                        for (let i = 0; i < pal.length; i++) w.u32(pal[i] >>> 0);
                    }
                } else if (op === 1) {
                    w.u32(entries.length >>> 0);
                    for (let i = 0; i < entries.length; i++) w.u32(entries[i] >>> 0);
                } else throw new Error('Unsupported editorSessionMeshMeta op: ' + op);
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_doc_session_mesh_meta_v1(handle >>> 0, op >>> 0, p, n), w.finish()));
                r.expectTag('FDM1');
                const cnt = r.u32(), slots = new Uint32Array(cnt);
                for (let i = 0; i < cnt; i++) slots[i] = r.u32();
                return slots;
            },
            editorSessionViews(ex, mem, handle) {
                const raw = ex.frame_wasm_alloc(88);
                if (!raw) throw new Error('WASM allocation failed');
                const ptr = (raw + 7) & ~7;
                try {
                    if (!ex.frame_wasm_doc_session_views_v1(handle >>> 0, ptr)) {
                        throw new Error('frame_wasm_doc_session_views_v1 failed');
                    }
                    const dv = new DataView(mem.buffer, ptr, 80);
                    const entityCount = dv.getUint32(0, true);
                    const selectedCount = dv.getUint32(4, true);
                    const meshMetaCount = dv.getUint32(8, true);
                    const sceneFrameStrideBytes = dv.getUint32(12, true);
                    const entityIdsPtr = dv.getUint32(16, true);
                    const guidsPtr = dv.getUint32(20, true);
                    const kindsPtr = dv.getUint32(24, true);
                    const parentSlotsPtr = dv.getUint32(28, true);
                    const flagsPtr = dv.getUint32(32, true);
                    const meshIndicesPtr = dv.getUint32(36, true);
                    const materialIdsPtr = dv.getUint32(40, true);
                    const worldFramesPtr = dv.getUint32(44, true);
                    const localSpheresPtr = dv.getUint32(48, true);
                    const siblingOrdersPtr = dv.getUint32(52, true);
                    const selectedListPtr = dv.getUint32(56, true);
                    const hostMeshMetaPtr = dv.getUint32(60, true);
                    const structureRevision = Number(dv.getBigUint64(64, true));
                    const transformRevision = Number(dv.getBigUint64(72, true));
                    const buf = mem.buffer;
                    return {
                        entityCount, selectedCount, meshMetaCount, sceneFrameStrideBytes,
                        structureRevision, transformRevision,
                        entityIds: entityCount && entityIdsPtr ? new Uint32Array(buf, entityIdsPtr, entityCount) : new Uint32Array(0),
                        guids: entityCount && guidsPtr ? new Uint8Array(buf, guidsPtr, entityCount * 16) : new Uint8Array(0),
                        kinds: entityCount && kindsPtr ? new Uint8Array(buf, kindsPtr, entityCount) : new Uint8Array(0),
                        parentSlots: entityCount && parentSlotsPtr ? new Uint32Array(buf, parentSlotsPtr, entityCount) : new Uint32Array(0),
                        flags: entityCount && flagsPtr ? new Uint8Array(buf, flagsPtr, entityCount) : new Uint8Array(0),
                        meshIndices: entityCount && meshIndicesPtr ? new Uint32Array(buf, meshIndicesPtr, entityCount) : new Uint32Array(0),
                        materialIds: entityCount && materialIdsPtr ? new Uint32Array(buf, materialIdsPtr, entityCount) : new Uint32Array(0),
                        worldFramesPtr,
                        localSpheres: entityCount && localSpheresPtr ? new Float32Array(buf, localSpheresPtr, entityCount * 4) : new Float32Array(0),
                        siblingOrders: entityCount && siblingOrdersPtr ? new Int32Array(buf, siblingOrdersPtr, entityCount) : new Int32Array(0),
                        selectedList: selectedCount && selectedListPtr ? new Uint32Array(buf, selectedListPtr, selectedCount) : new Uint32Array(0),
                        hostMeshMetaPtr,
                    };
                } finally {
                    ex.frame_wasm_free(raw);
                }
            },
            fvEncode(ex, alloc, takeBytes, flags, stream) {
                if (!(stream instanceof Uint8Array)) throw new Error('Invalid FrameValue stream');
                return callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_fv_encode_v1(flags >>> 0, p, n), stream);
            },
            fvDecode(ex, alloc, takeBytes, wire) {
                if (!(wire instanceof Uint8Array)) throw new Error('Invalid HASH value bytes');
                return callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_fv_decode_v1(p, n), wire);
            },
            fvStrings(ex, alloc, takeBytes, wire) {
                if (!(wire instanceof Uint8Array)) throw new Error('Invalid HASH value bytes');
                return callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_fv_strings_v1(p, n), wire);
            },
            plantFoliageShapes(ex, takeBytes, presetIdx, dayOfYear, coniferShape, density, leafSlenderness, twigThickness) {
                const raw = takeBytes(ex.frame_wasm_plant_foliage_shapes_v1(
                    presetIdx >>> 0, +dayOfYear, +coniferShape, +density, +leafSlenderness, +twigThickness));
                return new Float32Array(raw.buffer, raw.byteOffset, raw.byteLength >>> 2);
            },
            plantGardenPng(ex, takeBytes, presetIdx, dayOfYear, density) {
                return takeBytes(ex.frame_wasm_plant_garden_png_v1(presetIdx >>> 0, +dayOfYear, +density));
            },
            parseMTL(ex, alloc, takeBytes, text) {
                const bytes = textEncoder.encode(String(text || ''));
                const r = Reader(callBytes(ex, alloc, takeBytes, (p, n) => ex.frame_wasm_parse_mtl_v1(p, n), bytes));
                r.expectTag('MTL1');
                const cnt = r.u32(), out = [];
                for (let i = 0; i < cnt; i++) {
                    out.push({
                        name: r.str(),
                        h: r.f64(), s: r.f64(), l: r.f64(),
                        rough: r.f64(), metal: r.f64(), emm: r.f64(),
                        opac: r.f64(), ior: r.f64(), alphaMode: r.u8(),
                    });
                }
                return out;
            },
            writeIndexedMesh(ex, alloc, takeBytes, op, vtk, payload) {
                return callBytes(ex, alloc, takeBytes,
                    (p, n) => ex.frame_wasm_write_indexed_mesh_v1(op >>> 0, vtk ? 1 : 0, p, n), payload);
            },
        };
    }

    const morphHelpers = createMorphHelpers(textDecoder, textEncoder);

    return api;
}

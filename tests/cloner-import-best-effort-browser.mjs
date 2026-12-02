import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {mkdir,readFile,writeFile} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';
import {launch,ready} from '../tools/browser.mjs';

const sha=b=>createHash('sha256').update(b).digest('hex');

function makeBinarySTL(triangles,trailing=0){
  const buf=new ArrayBuffer(84+triangles.length*50+trailing),v=new DataView(buf);
  v.setUint32(80,triangles.length,true);
  triangles.forEach((tri,i)=>{
    const off=84+i*50;
    for(let k=0;k<3;k++)for(let j=0;j<3;j++)v.setFloat32(off+12+k*12+j*4,tri[k][j],true);
  });
  return Buffer.from(buf);
}

function makeGLB(doc,binBytes,{nulPad=false,trailing=0}={}){
  const jsonRaw=Buffer.from(JSON.stringify(doc),'utf8');
  const jsonPad=(4-(jsonRaw.length%4))%4;
  const jsonChunk=Buffer.concat([jsonRaw,Buffer.alloc(jsonPad,nulPad?0x00:0x20)]);
  const binPad=(4-(binBytes.length%4))%4;
  const binChunk=Buffer.concat([binBytes,Buffer.alloc(binPad,0)]);
  const total=12+8+jsonChunk.length+8+binChunk.length;
  const out=Buffer.alloc(total+trailing);
  out.writeUInt32LE(0x46546c67,0);out.writeUInt32LE(2,4);out.writeUInt32LE(total,8);
  out.writeUInt32LE(jsonChunk.length,12);out.writeUInt32LE(0x4e4f534a,16);jsonChunk.copy(out,20);
  const binOff=20+jsonChunk.length;
  out.writeUInt32LE(binChunk.length,binOff);out.writeUInt32LE(0x004e4942,binOff+4);binChunk.copy(out,binOff+8);
  return out;
}

export async function clonerImportBestEffortChecks(page){
  const checks=[],call=(n,a={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[n,a]);
  const check=(name,pass,detail)=>{checks.push({name,pass:!!pass,detail});if(!pass)throw Error(name+': '+JSON.stringify(detail));};
  const pixelDigest=async()=>{
    await call('diagnostics.frame',{frames:2});
    const pts=[];for(let y=150;y<=710;y+=80)for(let x=160;x<=860;x+=100)pts.push([x,y]);
    return JSON.stringify((await call('diagnostics.pixels',{points:pts.slice(0,64)})).colors);
  };

  // 1. Cloner 100x rescale regression (same scale as user's ~1.29x0.63x0.92mm STL)
  await call('scene.new');
  const tinyTris=[
    [[-0.64,-0.31,0],[0.64,-0.31,0],[0.64,0.31,0.92]],
    [[-0.64,-0.31,0],[0.64,0.31,0.92],[-0.64,0.31,0.92]],
    [[-0.64,-0.31,0],[0.64,-0.31,0],[0,-0.31,0.92]],
  ];
  const tinyStl=makeBinarySTL(tinyTris,12); // also tests trailing bytes tolerance
  await call('scene.open',{name:'tiny-part.stl',base64:tinyStl.toString('base64')});
  let state=await call('scene.inspect');
  const part=state.objects[0];
  check('Binary STL with trailing bytes opens with expected ~1mm size',part.bounds.max[0]-part.bounds.min[0]<2&&part.mesh.triangles===3,part.bounds);
  await page.locator('#rP').click();
  await page.locator('#rP').click();
  await call('diagnostics.frame',{frames:2});
  state=await call('scene.inspect');
  const scaledPart=state.objects[0];
  const scaledW=scaledPart.bounds.max[0]-scaledPart.bounds.min[0];
  check('Clicking + twice scales STL 100x',Math.abs(scaledW-128)<1,scaledPart.bounds);
  const cloner=await call('scene.create',{type:'cloner',inputs:[scaledPart.hash],params:{type:'matrix','count x':2,'count y':1,'count z':1,'spacing x':250}});
  await call('diagnostics.frame',{frames:2});
  state=await call('scene.inspect');
  const clonerNode=state.objects.find(o=>o.hash===cloner.hash);
  const clonerW=clonerNode.bounds.max[0]-clonerNode.bounds.min[0];
  check('Parenting 100x-rescaled STL under Cloner preserves 100x scale (no shrinking back to 1mm)',clonerW>350&&clonerW<410,{clonerW,bounds:clonerNode.bounds});
  await call('scene.select',{ids:[]});
  await page.locator('#rP').click();
  await call('diagnostics.frame',{frames:2});
  state=await call('scene.inspect');
  const rescaledW=state.objects.find(o=>o.hash===cloner.hash).bounds.max[0]-state.objects.find(o=>o.hash===cloner.hash).bounds.min[0];
  check('Rescaling whole scene with Cloner scales clones 10x, not 100x (no double-scaling)',rescaledW>3500&&rescaledW<4100,{rescaledW});

  // 2. Full Cloner attributes + GPU pixel proof (drawReplicaBatches 2..255 path!)
  await call('scene.new');
  const cube=await call('scene.create',{type:'cube',params:{'size x':40,'size y':40,'size z':40}});
  const mc=await call('scene.create',{type:'cloner',inputs:[cube.hash],params:{type:'matrix','count x':3,'count y':1,'count z':1,'spacing x':80,'spacing y':80,'spacing z':80}});
  await call('view.set',{index:0,single:true,mode:'object',shading:'solid',focus:mc.hash});
  await call('scene.select',{ids:[mc.hash]});
  const pxBase=await pixelDigest();
  await call('scene.update',{id:mc.hash,params:{'spacing x':180}});
  const pxSpacing=await pixelDigest();
  check('Matrix Cloner spacing x updates rendered GPU pixels in batched draw path',pxSpacing!==pxBase);
  await call('scene.update',{id:mc.hash,params:{'random position y':60,'random angle z':45,'random scale x':40,seed:1}});
  const pxSeed1=await pixelDigest();
  const repSeed1=await call('diagnostics.replicas',{id:mc.hash});
  check('Cloner random pos/angle/scale updates rendered GPU pixels',pxSeed1!==pxSpacing);
  await call('scene.update',{id:mc.hash,params:{seed:0}});
  const repSeed0=await call('diagnostics.replicas',{id:mc.hash});
  check('Cloner seed=0 produces distinct distribution from seed=1',JSON.stringify(repSeed0.copies)!==JSON.stringify(repSeed1.copies));
  await call('scene.update',{id:mc.hash,params:{'uniform scale':false,'random scale x':0,'random scale y':70,'random scale z':0}});
  const repNonUniform=await call('diagnostics.replicas',{id:mc.hash});
  check('Cloner uniform scale off applies independent axis scale',JSON.stringify(repNonUniform.copies)!==JSON.stringify(repSeed0.copies));

  // Verify moving the Cloner itself updates rendered GPU pixels
  const pxBeforeMove=await pixelDigest();
  await call('transform.set',{channel:'position',axis:1,value:120});
  const pxAfterMove=await pixelDigest();
  check('Moving Cloner updates rendered GPU pixels',pxAfterMove!==pxBeforeMove);

  // Verify live ArrowUp/ArrowDown and Escape on Cloner count x (staged field)
  await page.locator('#tabAttributes').click();
  const countX=page.locator('#attrContent input[data-field="count x"]');
  await countX.click();
  await countX.press('ArrowUp');
  await page.waitForTimeout(60);
  check('ArrowUp on Cloner count x live-updates viewport before Enter',(await call('diagnostics.replicas',{id:mc.hash,limit:0})).count===4);
  await countX.press('Escape');
  await page.waitForTimeout(60);
  check('Escape after live ArrowUp reverts Cloner count x',(await call('diagnostics.replicas',{id:mc.hash,limit:0})).count===3);
  await countX.click();
  await countX.press('ArrowUp');
  await countX.press('Enter');
  await page.waitForTimeout(60);
  check('Enter after live ArrowUp commits Cloner count x in one Undo',(await call('diagnostics.replicas',{id:mc.hash,limit:0})).count===4);
  await call('edit.history',{action:'undo'});
  await page.waitForTimeout(60);
  check('Undo restores count x after live ArrowUp',(await call('diagnostics.replicas',{id:mc.hash,limit:0})).count===3);

  // Radial Cloner attributes + GPU pixel proof
  await call('scene.update',{id:mc.hash,params:{type:'radial',count:5,radius:100,angle:360,'random position y':0,'random angle z':0,'random scale y':0}});
  await call('view.set',{focus:mc.hash});
  const pxRadial1=await pixelDigest();
  await call('scene.update',{id:mc.hash,params:{radius:220}});
  const pxRadial2=await pixelDigest();
  check('Radial Cloner radius updates rendered GPU pixels',pxRadial2!==pxRadial1);
  await call('scene.update',{id:mc.hash,params:{angle:120}});
  const pxRadial3=await pixelDigest();
  check('Radial Cloner angle updates rendered GPU pixels',pxRadial3!==pxRadial2);

  // Object Cloner targeting a Spline + moving target spline
  const circle=await call('scene.create',{type:'circle',params:{diameter:300}});
  await call('scene.update',{id:mc.hash,params:{type:'object',object:circle.hash,step:120,offset:0,align:'parallel'}});
  await call('diagnostics.frame',{frames:2});
  const pathRep1=await call('diagnostics.replicas',{id:mc.hash});
  await call('scene.update',{id:mc.hash,params:{offset:40,align:'tangent'}});
  const pathRep2=await call('diagnostics.replicas',{id:mc.hash});
  check('Spline Object Cloner offset and align update replicas',pathRep1.count>2&&JSON.stringify(pathRep1.copies)!==JSON.stringify(pathRep2.copies));
  await call('scene.select',{ids:[circle.hash]});
  await call('transform.set',{channel:'position',axis:0,value:250});
  await call('diagnostics.frame',{frames:2});
  const pathRep3=await call('diagnostics.replicas',{id:mc.hash});
  const avgX2=pathRep2.copies.reduce((s,c)=>s+c.worldMatrix[12],0)/pathRep2.copies.length;
  const avgX3=pathRep3.copies.reduce((s,c)=>s+c.worldMatrix[12],0)/pathRep3.copies.length;
  check('Moving target spline moves Spline Object Cloner copies',Math.abs((avgX3-avgX2)-250)<1,{avgX2,avgX3});

  // 3. GLB / glTF best-effort import + shared-mesh Merge
  const webpBytes=await page.evaluate(async()=>{
    const c=document.createElement('canvas');c.width=c.height=4;
    const ctx=c.getContext('2d');ctx.fillStyle='#ff4422';ctx.fillRect(0,0,4,4);
    const b=await new Promise(r=>c.toBlob(r,'image/webp'));
    return Array.from(new Uint8Array(await b.arrayBuffer()));
  });
  const webpBuf=Buffer.from(webpBytes);
  // Build binary buffer: 4 vertices (3 valid + 1 welded duplicate) + 6 indices (1 valid tri + 1 degenerate welded tri) + UV + WebP image + garbage image
  const pos=new Float32Array([0,0,0, 1,0,0, 0,1,0, 0,0,0]);
  const uv=new Float32Array([0,0, 1,0, 0,1, 0,0]);
  const idx=new Uint16Array([0,1,2, 0,3,1]);
  const lineIdx=new Uint16Array([0,1]);
  const badImg=Buffer.from('not-a-valid-png');
  const pad4=b=>Buffer.concat([b,Buffer.alloc((4-(b.length%4))%4)]);
  const bPos=pad4(Buffer.from(pos.buffer)),bUv=pad4(Buffer.from(uv.buffer)),bIdx=pad4(Buffer.from(idx.buffer)),bLine=pad4(Buffer.from(lineIdx.buffer)),bWebp=pad4(webpBuf),bBad=pad4(badImg);
  const bin=Buffer.concat([bPos,bUv,bIdx,bLine,bWebp,bBad]);
  let off=0;const bv=(buf,rawLen)=>{const r={buffer:0,byteOffset:off,byteLength:rawLen};off+=buf.length;return r;};
  const bufferViews=[bv(bPos,pos.byteLength),bv(bUv,uv.byteLength),bv(bIdx,idx.byteLength),bv(bLine,lineIdx.byteLength),bv(bWebp,webpBuf.length),bv(bBad,badImg.length)];
  const trickyDoc={
    asset:{version:'2.0'},
    extensionsRequired:['EXT_texture_webp','KHR_materials_emissive_strength','FUTURE_UNSUPPORTED_EXT'],
    buffers:[{byteLength:bin.length}],
    bufferViews,
    accessors:[
      {bufferView:0,componentType:5126,count:4,type:'VEC3'},
      {bufferView:1,componentType:5126,count:4,type:'VEC2'},
      {bufferView:2,componentType:5123,count:6,type:'SCALAR'},
      {bufferView:3,componentType:5123,count:2,type:'SCALAR'},
      {componentType:5126,count:3,type:'VEC3'} // Draco-only (no bufferView)
    ],
    images:[{bufferView:4,mimeType:'image/webp'},{bufferView:5,mimeType:'image/png'}],
    textures:[{extensions:{EXT_texture_webp:{source:0}}},{source:1}],
    materials:[{
      name:'WebP_HDR',
      pbrMetallicRoughness:{baseColorFactor:[1.2,-0.1,0.5,1],baseColorTexture:{index:0},roughnessFactor:1.2,metallicFactor:-0.1},
      normalTexture:{index:1,scale:-0.5},
      emissiveFactor:[2.5,1.0,0.5],
      alphaMode:'MASK',alphaCutoff:1.5,
      extensions:{KHR_materials_emissive_strength:{emissiveStrength:3}}
    }],
    meshes:[
      {name:'GoodAndLineAndDraco',primitives:[
        {attributes:{POSITION:0,TEXCOORD_0:1},indices:2,material:0,mode:4},
        {attributes:{POSITION:0},indices:3,mode:1}, // LINES primitive -> skipped
        {attributes:{POSITION:4},extensions:{KHR_draco_mesh_compression:{bufferView:0,attributes:{POSITION:0}}}} // Draco-only -> skipped
      ]},
      {name:'DracoOnly',primitives:[{attributes:{POSITION:4},extensions:{KHR_draco_mesh_compression:{bufferView:0,attributes:{POSITION:0}}}}]}
    ],
    skins:[{joints:[2]}],
    scenes:[{nodes:[0,1,2,3]}],
    nodes:[
      {name:'SharedA',mesh:0,skin:0,translation:[0,0,0]},
      {name:'SharedB',mesh:0,translation:[2,0,0],rotation:[0,0,0,2]},
      {name:'ZeroBone',scale:[0,0,0]},
      {name:'SkippedDracoNode',mesh:1}
    ]
  };
  const trickyGLB=makeGLB(trickyDoc,bin,{nulPad:true,trailing:16});
  await call('scene.open',{name:'tricky.glb',base64:trickyGLB.toString('base64')});
  const glbOpen=await call('scene.inspect');
  const glbMeshes=glbOpen.objects.filter(o=>o.mesh);
  check('Tricky real-world GLB (WebP, skin, HDR, lines, NUL-pad, Draco-partial, broken 2nd image, zero-scale bone) opens cleanly',
    glbMeshes.length===2&&glbMeshes.every(m=>m.mesh.triangles===1)&&glbOpen.materials.some(m=>m.name==='WebP_HDR'&&m.colorAsset&&!m.normalAsset),
    {meshes:glbMeshes.map(m=>m.mesh),materials:glbOpen.materials});
  // Test Merge of shared-mesh GLB (previously crashed in mergeFile with TypeError on 2nd node!)
  await page.evaluate(async b64=>{
    const bytes=Uint8Array.from(atob(b64),c=>c.charCodeAt(0));
    await frameEngine.loadFile(new File([bytes],'tricky-merge.glb'),{merge:true});
  },trickyGLB.toString('base64'));
  const glbAfterMerge=await call('scene.inspect');
  check('Merging shared-mesh GLB succeeds without crash',glbAfterMerge.objects.filter(o=>o.mesh).length===4);

  // 4. HASH best-effort with unrecognized future spline params/type, material slots, appearance tags, camera, units, object type
  await call('scene.new');
  const hCube=await call('scene.create',{type:'cube'});
  const hCircle=await call('scene.create',{type:'circle'});
  const hMat=await call('material.create',{name:'BestEffortMat',params:{h:120,s:80,l:50}});
  await call('material.assign',{id:hCube.hash,material:hMat.uid});
  const exportedHash=await call('scene.export',{includeData:true});
  const mutatedHashBase64=await page.evaluate(async([base64,cubeHash,circleHash])=>{
    const bytes=Uint8Array.from(atob(base64),c=>c.charCodeAt(0));
    const blob=new Blob([bytes]),reader=FrameHash.reader(blob),index=await reader.index();
    const {K,T}=FrameHash;
    const records=[];
    for(const [id,entry]of index){
      if(entry.unsupported)continue;
      const value=await reader.read(entry);
      records.push({id,type:entry.type,value});
    }
    const getRec=id=>records.find(r=>r.id===id);
    // (a) Corrupt camera to unfamiliar future length 40 & units to unknown [99,99]
    const camRec=getRec(K.camera);if(camRec)camRec.value=new Float64Array(40);
    const unitsRec=getRec(K.units);if(unitsRec)unitsRec.value=new Uint8Array([99,99]);else records.push({id:K.units,type:T.bytes,value:new Uint8Array([99,99])});
    // (b) Extend material parameters to 30 doubles and add unknown appearance tag UID on hCube
    const mats=getRec(K.materials).value;
    const matParam=getRec(FrameHash.address(mats[0],'parameters'));
    const wider=new Float64Array(30);wider.set(matParam.value);wider[28]=123.45;matParam.value=wider;
    const allRec=getRec(K.all);
    const unknownTagUID=FrameHash.newId();
    const tagsRec=getRec(FrameHash.address(cubeHash,'tags'));
    if(tagsRec)tagsRec.value=[...tagsRec.value,unknownTagUID];
    else records.push({id:FrameHash.address(cubeHash,'tags'),type:T.ids,value:[unknownTagUID]});
    // (c) Append an extra unknown parameter + trailing bytes to hCircle's SPL1 blob
    const spRec=getRec(FrameHash.address(circleHash,'spline'));
    const sp=spRec.value;
    const v=new DataView(sp.buffer,sp.byteOffset,sp.byteLength);
    const paramCount=v.getUint16(5,true);
    const keyBytes=new TextEncoder().encode('future_unknown_param');
    const extraParam=new Uint8Array(2+keyBytes.length+1+8);
    const ev=new DataView(extraParam.buffer);
    ev.setUint16(0,keyBytes.length,true);extraParam.set(keyBytes,2);ev.setUint8(2+keyBytes.length,0);ev.setFloat64(3+keyBytes.length,42,true);
    // Insert right after paramCount (at offset 7) and also add 4 trailing bytes
    const patchedSp=new Uint8Array(sp.length+extraParam.length+4);
    patchedSp.set(sp.subarray(0,7),0);
    new DataView(patchedSp.buffer).setUint16(5,paramCount+1,true);
    patchedSp.set(extraParam,7);
    patchedSp.set(sp.subarray(7),7+extraParam.length);
    patchedSp.set([1,2,3,4],patchedSp.length-4);
    spRec.value=patchedSp;
    // (d) Add an extra object with unknown spline type byte 250 + unknown stock library + unknown future object type 99
    const futureObj=FrameHash.newId();
    allRec.value=[...allRec.value,futureObj];
    records.push({id:FrameHash.address(futureObj,'type'),type:T.bytes,value:new Uint8Array([99])});
    records.push({id:FrameHash.address(futureObj,'name'),type:T.text,value:'FutureObj'});
    const futureSpline=new Uint8Array(8);
    new DataView(futureSpline.buffer).setUint32(0,0x31504c53,true);futureSpline[4]=250;
    records.push({id:FrameHash.address(futureObj,'spline'),type:T.bytes,value:futureSpline});
    records.push({id:FrameHash.address(futureObj,'parameters'),type:T.value,value:{version:1,tags:[],animation:[],library:{type:'future_stock',params:{foo:1},slots:[]}}});
    // Pack all records + 1 raw future extension record of type 222
    const packed=await Promise.all(records.map(r=>FrameHash.pack(r)));
    const ext=new Uint8Array(29);const extView=new DataView(ext.buffer);
    extView.setUint16(0,222,true);ext.set(Uint8Array.from(FrameHash.newId().match(/../g),h=>parseInt(h,16)),2);extView.setBigUint64(18,3n,true);ext.set([7,8,9],26);
    const outBlob=new Blob([...packed.map(p=>p.blob),ext]);
    const buf=new Uint8Array(await outBlob.arrayBuffer());
    let binStr='';for(let i=0;i<buf.length;i++)binStr+=String.fromCharCode(buf[i]);
    return btoa(binStr);
  },[exportedHash.base64,hCube.hash,hCircle.hash]);
  await call('scene.open',{name:'future-best-effort.hash',base64:mutatedHashBase64});
  const bestHash=await call('scene.inspect');
  check('HASH with unfamiliar spline param/type, material slots, appearance tag, camera, units, object type, library opens recognized objects',
    bestHash.objects.length===3&&bestHash.objects.some(o=>o.type==='cube')&&bestHash.objects.some(o=>o.type==='circle')&&bestHash.objects.some(o=>o.name==='FutureObj')&&bestHash.materials.some(m=>m.name==='BestEffortMat'),
    {objects:bestHash.objects.map(o=>({name:o.name,type:o.type})),materials:bestHash.materials.map(m=>m.name)});

  // 5. Other importers best-effort (ASCII STL, SVG with text/image/filter + path, OBJ/PLY/VTK with 1 bad face + 1 valid face)
  const asciiStl='solid test\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 10 0 0\nvertex 0 10 0\nendloop\nendfacet\nfacet normal 0 0 1\nouter loop\nvertex NaN 0 0\nvertex 1 0 0\nvertex 0 1 0\nendloop\nendfacet\nendsolid test\n';
  const stlRes=await call('scene.open',{name:'ascii.stl',base64:Buffer.from(asciiStl).toString('base64')});
  check('ASCII STL with 1 NaN triangle + 1 valid triangle opens valid triangle',stlRes.objects.length===1&&stlRes.objects[0].mesh.triangles===1,stlRes.objects[0]?.mesh);

  const mixedSvg='<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100"><text x="10" y="10">Label</text><image href="x.png"/><path filter="url(#f)" d="M0 0L5 5"/><path d="M0 0 C1 2"/><use href="#missing"/><path id="ok" d="M0 0 L20 0 L20 20 Z"/></svg>';
  const svgRes=await call('scene.open',{name:'mixed.svg',base64:Buffer.from(mixedSvg).toString('base64')});
  check('SVG with unsupported text/image/filter/bad-path opens valid vector path',svgRes.objects.filter(o=>o.spline).length===1,svgRes.objects);

  const mixedObj='v 0 0 0\nv 10 0 0\nv 0 10 0\nvt 0 0\nf 1/99 2/1 3/1\nf 1 2 999\n';
  const objRes=await call('scene.open',{name:'mixed.obj',base64:Buffer.from(mixedObj).toString('base64')});
  check('OBJ with bad vt and 1 bad face opens valid face',objRes.objects[0].mesh.triangles===1,objRes.objects[0]?.mesh);

  const mixedPly='ply\nformat ascii 1.0\ncustom_unknown_header foo\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nelement face 2\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n10 0 0\n0 10 0\n3 0 1 99\n3 0 1 2\n';
  const plyRes=await call('scene.open',{name:'mixed.ply',base64:Buffer.from(mixedPly).toString('base64')});
  check('PLY with unknown header and 1 bad face opens valid face',plyRes.objects[0].mesh.triangles===1,plyRes.objects[0]?.mesh);

  const mixedVtk='# vtk DataFile Version 3.0\ntest\nASCII\nDATASET POLYDATA\nPOINTS 3 float\n0 0 0 10 0 0 0 10 0\nPOLYGONS 2 8\n3 0 1 99\n3 0 1 2\n';
  const vtkRes=await call('scene.open',{name:'mixed.vtk',base64:Buffer.from(mixedVtk).toString('base64')});
  check('VTK with 1 bad cell opens valid triangle',vtkRes.objects[0].mesh.triangles===1,vtkRes.objects[0]?.mesh);

  // 6. Top-left 3-second "Failed to import" notice on unopenable file
  const beforeFail=await call('scene.inspect');
  let failed=false;
  try{await call('scene.open',{name:'corrupt.glb',base64:Buffer.from('not-a-glb-at-all').toString('base64')});}catch{failed=true;}
  const notice=await page.evaluate(()=>{
    const el=document.getElementById('frame-import-notice');
    if(!el)return null;
    const r=el.getBoundingClientRect(),host=document.getElementById('frame-engine-host').getBoundingClientRect();
    return {text:el.textContent,left:Math.round(r.left-host.left),top:Math.round(r.top-host.top)};
  });
  check('Unopenable file preserves scene and shows top-left "Failed to import" notice',
    failed&&notice?.text==='Failed to import'&&notice.left===8&&notice.top===8&&JSON.stringify((await call('scene.inspect')).objects)===JSON.stringify(beforeFail.objects),
    notice);
  await page.waitForTimeout(3200);
  const stillThere=await page.evaluate(()=>!!document.getElementById('frame-import-notice'));
  check('"Failed to import" notice auto-clears after 3 seconds',!stillThere);

  return {pass:true,checks};
}

if(process.argv[1]===fileURLToPath(import.meta.url)){
  const s=await launch({headless:true}),errors=[],consoleErrors=[];
  try{
    s.page.on('pageerror',e=>errors.push(e.message));
    s.page.on('console',m=>{if(m.type()==='error')consoleErrors.push(m.text());});
    await ready(s.page);
    await s.page.evaluate(()=>{
      window.__qaGPU=[];const d=frameEngine.renderer.device;
      d.addEventListener('uncapturederror',e=>__qaGPU.push(e.error.message));
      d.pushErrorScope('validation');
    });
    const r=await clonerImportBestEffortChecks(s.page);
    r.gpu=await s.page.evaluate(async()=>{
      await frameEngine.renderer.device.queue.onSubmittedWorkDone();
      return {validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,uncaptured:__qaGPU};
    });
    r.errors=errors;r.consoleErrors=consoleErrors;
    r.pass&&=!errors.length&&!consoleErrors.length&&!r.gpu.validation&&!r.gpu.uncaptured.length;
    r.indexSHA256=sha(await readFile(new URL('../index.html',import.meta.url)));
    await mkdir(new URL('results/',import.meta.url),{recursive:true});
    await writeFile(new URL('results/cloner-import-best-effort-browser.json',import.meta.url),JSON.stringify(r,null,2));
    console.log(JSON.stringify({pass:r.pass,checks:r.checks.length,gpu:r.gpu,errors,consoleErrors},null,2));
    process.exitCode=r.pass?0:1;
  }catch(e){
    console.error(e.stack||e);process.exitCode=1;
  }finally{await s.close();}
}

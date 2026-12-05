#!/usr/bin/env node
// Compact authored HASH v1 fixtures. No generated surface meshes, timestamps,
// random UUIDs, external images, plugin downloads, or browser/GPU are required.
import assert from 'node:assert/strict';
import {readFile, writeFile, mkdir} from 'node:fs/promises';
import {createHash, webcrypto} from 'node:crypto';
import {dirname, resolve, join} from 'node:path';
import {fileURLToPath} from 'node:url';

globalThis.crypto ??= webcrypto;
export const MAX_TOTAL_BYTES = 2_000_000; // Decimal MB: stricter than two MiB.
export const SCENE_FILES = Object.freeze([
  'pro-cad-assembly.hash',
  'pro-spline-industrial.hash',
  'pro-materials-lighting.hash',
  'pro-animation-physics.hash',
  'pro-large-scale-10km.hash',
  'pro-organic-landscape.hash',
]);
export const repoRoot = fileURLToPath(new URL('../../', import.meta.url));
const sceneDir = dirname(fileURLToPath(import.meta.url));
const shapeTypes = [
  'spline', 'square', 'circle', 'polyhedron', 'text', 'helix', 'gear', 'pulley',
  'spline_patch', 'extrude', 'sweep', 'lathe', 'boolean', 'cube', 'cylinder',
  'tube', 'sphere', 'capsule', 'nut', 'washer', 'bolt', 'render', 'instance',
  'cloner', 'symmetry', 'target', 'unite',
];
const materialKeys = [
  'h', 's', 'l', 'emm', 'rough', 'metal', 'opac', 'bump',
  'opacityChannel', 'roughChannel', 'metalChannel', 'aoChannel',
  'alphaMode', 'alphaCutoff', 'aoStrength', 'heightBump', 'normalY',
  'ior', 'sss', 'sssRadius',
];
const materialDefaults = [
  0, 0, 50, 0, 50, 0, 0, 0, 4, 0, 0, 0, 0, 50, 100, 0, 1, 1.5, 0, 1,
];
export const PLANT_PRESETS = Object.freeze([
  'bush', 'spruce', 'oak', 'poplar', 'pine', 'birch', 'palm', 'willow',
  'fern', 'shrub', 'grass', 'tall-grass', 'daisy', 'poppy', 'lavender', 'iris',
]);

function between(source, first, last) {
  const a = source.indexOf(first), b = source.indexOf(last, a + first.length);
  assert(a >= 0 && b > a, 'Production extraction anchors changed: ' + first);
  return source.slice(a, b);
}

let codecsPromise;
export function loadProductionCodecs() {
  return codecsPromise ??= (async () => {
    const html = await readFile(join(repoRoot, 'index.html'), 'utf8');
    // Deliberately use the production codec with its supported uncompressed
    // path. This avoids zlib-version/OS differences in committed golden bytes.
    // DecompressionStream remains available for reading native compressed output.
    const H = new Function('CompressionStream',
      between(html, 'function createFrameHashCodec(){', 'const FrameHash=createFrameHashCodec();') +
      '\nreturn createFrameHashCodec();')(undefined);
    const kernel = html.match(/<script id="frame-spline-kernel"[^>]*>([\s\S]*?)<\/script>/);
    assert(kernel, 'Missing production spline kernel');
    const K = new Function(kernel[1] + '\nreturn FrameSplineKernel();')();
    const definitionsSource = between(html, 'const approximation = ', '\nconst polygonGenerator=');
    const boltLabels = html.match(/^const boltLabels = .+;$/m)?.[0];
    assert(boltLabels, 'Missing production hardware labels');
    const parameterSource = between(html, 'const FrameParameters=(()=>{', 'const FrameFields=(()=>{');
    const authorDataSource = between(html, 'const FrameAuthorData=(()=>{', 'const FrameParameters=(()=>{');
    const splineSource = between(html, 'function frameCellLoops(', '// The cubic kernel, workers and GPU pipelines are lazy');
    const tagSource = between(html, 'const curvatureModes=', 'const materials = [{uid:');
    const validatePhysics = between(html, 'function frameValidatePatchUV(', 'function frameAuthoring(');
    const validateAuthoring = between(html, 'function frameValidateMorphKeys(', 'function frameUIMaterialSlots(');
    // The only host stub is "no optional plugin is loaded". All schema/codec/
    // cage validation below is the shipped implementation, not a second codec.
    const factory = new Function('types', 'FrameValue', 'FramePlugins', 'K',
      boltLabels + '\n' + definitionsSource +
      '\nconst defaults = fields => Object.fromEntries(Object.entries(fields).map(([k,v])=>[k,Array.isArray(v)?v[0]:v]));\n' +
      authorDataSource + parameterSource + tagSource + splineSource +
      '\nconst S=createFrameSplineCodec(types);const FrameSpline={encodeShape:S.encode,K:()=>K};\n' +
      validatePhysics + validateAuthoring +
      '\nreturn {S,plants:FramePlants,definitions,validateAuthoring:frameValidateAuthoring,validateAuthorData:FrameAuthorData.envelope};');
    return {H, K, ...factory(shapeTypes, H.values, {owner: () => null}, K)};
  })();
}

const id = text => createHash('sha256').update('frame-pro-w3f-v1/' + text).digest('hex').slice(0, 32);
const q = n => Math.round(n * 1e9) / 1e9;
const vadd = (a, b) => a.map((n, k) => n + b[k]);
const vsub = (a, b) => a.map((n, k) => n - b[k]);
const vmul = (a, s) => a.map(n => n * s);
const unit = a => vmul(a, 1 / Math.hypot(...a));
const cross = (a, b) => [a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]];
const matrix = (x=0, y=0, z=0) => [1,0,0, 0,1,0, 0,0,1, x,y,z];
const rotateX = (angle, pos=[0,0,0]) => {
  const c=q(Math.cos(angle)), s=q(Math.sin(angle));
  return [1,0,0, 0,c,s, 0,-s,c, ...pos];
};
function lookingAt(eye, target) {
  const x = unit(vsub(target, eye)), z = unit(cross(x, [0,1,0])), y = cross(z, x);
  return [...x, ...y, ...z, ...eye].map(q);
}
function viewCamera(eye, target, span, shading=4) {
  const d=vsub(eye,target), distance=Math.hypot(...d);
  let yaw = Math.atan2(d[0],d[2]) + Math.PI;
  if (yaw>Math.PI) yaw-=2*Math.PI;
  return Float64Array.from([q(yaw),q(Math.asin(d[1]/distance)),1,0,0,
    ...target,...eye,q(distance),target[0],target[2],span,
    target[0],target[1],span,target[2],target[1],span,0,1,shading,3,3,3]);
}

// Use Native's canonical deterministic tag identity convention, so fixture
// identity is already valid on either side of an ordinary native round-trip.
// Guid128 wire halves are little endian (core/types.hpp); hash_codec.cpp owns
// makeUniqueTagUid. These helpers create fixture IDs only, never decode HASH.
const MASK64=(1n<<64n)-1n;
function mix64(x) {
  x=(x+0x9e3779b97f4a7c15n)&MASK64;
  x=((x^(x>>30n))*0xbf58476d1ce4e5b9n)&MASK64;
  x=((x^(x>>27n))*0x94d049bb133111ebn)&MASK64;
  return x^(x>>31n);
}
const guid = hex => {const b=Buffer.from(hex,'hex');return [b.readBigUInt64LE(0),b.readBigUInt64LE(8)];};
const guidHex = (lo,hi) => {const b=Buffer.alloc(16);b.writeBigUInt64LE(lo&MASK64,0);b.writeBigUInt64LE(hi&MASK64,8);return b.toString('hex');};
function tagId(owner, ref='00000000000000000000000000000000', kind='material', slot=1) {
  const [ol,oh]=guid(owner),[rl,rh]=guid(ref);
  const [domain,extra]=kind==='uv'?[0x5441475556434f52n,0x5556555655565556n]:
    kind==='mask'?[0x5441474641434553n,BigInt(slot)]:[0x5441474d41544552n,0xa5a55a5an];
  const a=mix64(oh^mix64(rl^domain)),b=mix64(ol^mix64(rh^extra));
  return guidHex(a^mix64(b^domain), b^mix64(a^extra));
}
function quadTagId(owner) {
  const [lo,hi]=guid(owner);
  return guidHex(hi^0x5155414450415443n,lo^0x9e3779b97f4a7c15n);
}

function builder(file, title, documentation) {
  const s={file,title,objects:[],materials:[],tags:[],assets:[],expectations:{},
    global:{version:1,frame:0,total:120,materials:[],documentation:'# '+title+'\n\n'+documentation+'\n'}};
  s.add=(type,name,parent=null,params={},pos=[0,0,0],extra={})=>{
    const n={hash:id(file+'/object/'+name),type,name,parent:parent?.hash||parent,
      matrix:matrix(...pos),params,tags:[],...extra};
    assert(!s.objects.some(o=>o.hash===n.hash),'Duplicate object name: '+name);
    s.objects.push(n);return n;
  };
  s.material=(name,changes={})=>{
    const values=materialDefaults.slice();
    for (const [k,v] of Object.entries(changes)) {
      assert(materialKeys.includes(k),'Unknown material field '+k);values[materialKeys.indexOf(k)]=v;
    }
    const m={uid:id(file+'/material/'+name),name,values,maps:Array(8).fill(null)};
    s.materials.push(m);return m;
  };
  s.paint=(n,m,mask=null)=>{
    const slot=n.tags.filter(t=>t.mask).length+1;
    const t={uid:tagId(n.hash,m.uid,mask?'mask':'material',slot),owner:n.hash,material:m.uid,...mask?{mask}:{}};
    n.tags.push(t);s.tags.push(t);return t;
  };
  s.uv=(n,uv)=>{
    const t={uid:tagId(n.hash,undefined,'uv'),owner:n.hash,uv:Float32Array.from(uv)};
    n.tags.push(t);s.tags.push(t);return t;
  };
  s.camera=(name,eye,target,{environment='default',active=true,span=200,renderer='Viewport'}={})=>{
    const n=s.add('render',name,null,{'resolution x':1280,'resolution y':720,samples:64,
      renderer,realtime:'off','realtime during navigation':true,environment,'environment image':''},eye,
      {matrix:lookingAt(eye,target),enabled:active});
    if(active) s.cameraRecord=viewCamera(eye,target,span,renderer==='Viewport'?4:6);
    return n;
  };
  s.light=(parent=null)=>{
    return s.add('infinite','Directional key light',parent,{},[0,0,0],
      {matrix:lookingAt([0,0,0],[1,-1,.4]),light:[85,6500,12]});
  };
  return s;
}
const authored = extra => ({version:1,tags:[],animation:[],...extra});
function cage(angle=12) {
  return {version:2,approximation:{angle},next:10000,vertices:{},segments:{},sequences:[],freeHandles:{}};
}
function segment(d,a,b,ha,hb,soft=true) {
  const k=Object.keys(d.segments).length,e='e'+k,seq='q'+k;
  ha??=vmul(vsub(d.vertices[b],d.vertices[a]),1/3);
  hb??=vmul(vsub(d.vertices[a],d.vertices[b]),1/3);
  d.segments[e]={id:e,a,b,ha:ha.map(q),hb:hb.map(q),sequence:seq,soft};
  d.sequences.push({id:seq,closed:false,first:a,segments:[e]});
  return e;
}
function ring(radius=10,offset=0) {
  const d=cage(20),h=q(radius*.5522847498307936);
  const pts=[[radius,0,0],[0,radius,0],[-radius,0,0],[0,-radius,0]];
  const ta=[[0,h,0],[-h,0,0],[0,-h,0],[h,0,0]];
  pts.forEach((p,i)=>d.vertices['v'+i]=vadd(p,[offset,0,0]));
  for(let i=0;i<4;i++) segment(d,'v'+i,'v'+((i+1)%4),ta[i],vmul(ta[(i+1)%4],-1));
  return d;
}
function industrialCage() {
  const d=cage(18),ny=3,nx=3,dy=z=>-.006*(z-45),height=z=>60-.003*(z-45)**2;
  for(let z=0;z<=ny;z++)for(let x=0;x<=nx;x++)d.vertices['v'+(z*4+x)]=[x*40,q(height(z*30)),z*30];
  for(let z=0;z<=ny;z++)for(let x=0;x<nx;x++)segment(d,'v'+(z*4+x),'v'+(z*4+x+1));
  for(let z=0;z<ny;z++)for(let x=0;x<=nx;x++)segment(d,'v'+(z*4+x),'v'+((z+1)*4+x),
    [0,10*dy(z*30),10],[0,-10*dy((z+1)*30),-10]);
  // Front wall changes cross-tangent planes by about 75 degrees.
  for(let x=0;x<4;x++) {
    d.vertices['v'+(16+x)]=[x*40,0,0];segment(d,'v'+x,'v'+(16+x),null,null,false);
    if(x)segment(d,'v'+(15+x),'v'+(16+x),null,null,false);
  }
  d.vertices.v20=[145,72,-18];segment(d,'v3','v20',[12,10,-4],[-8,-1,8],true);
  return d;
}
function heightGrid(nx,nz,step,height,dx,dz) {
  const d=cage(18),key=(x,z)=>'v'+(z*(nx+1)+x);
  for(let z=0;z<=nz;z++)for(let x=0;x<=nx;x++)d.vertices[key(x,z)]=[x*step,q(height(x*step,z*step)),z*step];
  for(let z=0;z<=nz;z++)for(let x=0;x<nx;x++)segment(d,key(x,z),key(x+1,z),
    [step/3,dx(x*step,z*step)*step/3,0],[-step/3,-dx((x+1)*step,z*step)*step/3,0]);
  for(let z=0;z<nz;z++)for(let x=0;x<=nx;x++)segment(d,key(x,z),key(x,z+1),
    [0,dz(x*step,z*step)*step/3,step/3],[0,-dz(x*step,(z+1)*step)*step/3,-step/3]);
  return d;
}
function foldedCoupon() {
  const p=[],ix=[],length=24;let x=0,y=0;
  for(const [i,a] of [0,0,20,80].entries()){
    if(i){x+=length*Math.cos(a*Math.PI/180);y+=length*Math.sin(a*Math.PI/180);}
    p.push(q(x),q(y),0,q(x),q(y),24);
  }
  for(let i=0;i<3;i++){const a=i*2,b=a+2;ix.push(a,b,b+1,a,b+1,a+1);}
  return {positions:Float32Array.from(p),indices:Uint32Array.from(ix)};
}
function boxMesh(x,y,z) {
  return {positions:Float32Array.from([0,0,0,x,0,0,x,y,0,0,y,0,0,0,z,x,0,z,x,y,z,0,y,z]),
    indices:Uint32Array.from([0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5])};
}
function planeMesh(w,h) {
  return {positions:Float32Array.from([0,0,0,w,0,0,w,h,0,0,h,0]),
    indices:Uint32Array.from([0,1,2,0,2,3])};
}
function crc32(bytes){let crc=0xffffffff;for(const byte of bytes){crc^=byte;for(let i=0;i<8;i++)crc=(crc>>>1)^(0xedb88320&-(crc&1));}return (crc^0xffffffff)>>>0;}
function alphaPNG() {
  // One 4x4 RGBA image with alpha 0/85/170/255. Zlib stored block, no compressor.
  const raw=Buffer.alloc(68);
  for(let y=0;y<4;y++)for(let x=0;x<4;x++){const at=y*17+1+x*4;raw[at]=50;raw[at+1]=170;raw[at+2]=230;raw[at+3]=x*85;}
  let a=1,b=0;for(const v of raw){a=(a+v)%65521;b=(b+a)%65521;}
  const block=Buffer.alloc(raw.length+11);block.set([0x78,0x01,0x01],0);
  block.writeUInt16LE(raw.length,3);block.writeUInt16LE(raw.length^0xffff,5);raw.copy(block,7);block.writeUInt32BE((b*65536+a)>>>0,7+raw.length);
  const chunk=(name,data)=>{const t=Buffer.from(name),out=Buffer.alloc(data.length+12);out.writeUInt32BE(data.length);t.copy(out,4);data.copy(out,8);out.writeUInt32BE(crc32(Buffer.concat([t,data])),8+data.length);return out;};
  const header=Buffer.alloc(13);header.writeUInt32BE(4,0);header.writeUInt32BE(4,4);header[8]=8;header[9]=6;
  return Buffer.concat([Buffer.from([137,80,78,71,13,10,26,10]),chunk('IHDR',header),chunk('IDAT',block),chunk('IEND',Buffer.alloc(0))]);
}

function cadScene() {
  const s=builder(SCENE_FILES[0],'CAD assembly',
    'Millimetre assembly with live CAD generators, hardware, a four-level affine hierarchy, custom pivots, shear, Instances and Symmetry. Three folded coupons use 15, 44 and 80 degree polygon crease angles.');
  const steel=s.material('Brushed steel',{h:210,s:8,l:65,rough:32,metal:92});
  const copper=s.material('Copper accents',{h:25,s:66,l:52,rough:27,metal:90});
  const dark=s.material('Dark fixture',{h:220,s:10,l:22,rough:70});
  const root=s.add('group','CAD assembly');
  s.paint(root,steel);
  s.paint(s.add('cube','Assembly plinth',root,{'size x':400,'size y':8,'size z':220},[-170,-8,-65]),dark);
  const stage=s.add('group','Nested mounting frame',root,{},[-90,0,-10],{pivot:matrix(12,5,3)});
  const shear=s.add('group','Sheared bracket frame',stage,{},[0,0,0],{matrix:[1,0,0,.18,1,0,.06,.12,1,0,0,0],pivot:matrix(4,2,1)});
  const fitting=s.add('group','Fourth-level spindle pivot',shear,{},[10,0,0],{pivot:matrix(3,0,2)});
  const bolt=s.add('bolt','DIN 912 M6 x 20',fitting,{type:'DIN 912',size:'M6',length:20,'angle approximation':24});
  s.paint(bolt,steel);
  s.paint(s.add('nut','M6 regular nut',fitting,{type:'regular',size:'M6','angle approximation':24},[16,0,0]),copper);
  s.paint(s.add('washer','DIN 125 M6 washer',fitting,{type:'DIN 125',size:'M6','angle approximation':24},[30,0,0]),steel);
  s.paint(s.add('instance','Installed bolt instance',stage,{object:bolt.hash},[0,0,35],{pivot:matrix(0,0,0)}),copper);
  const gear=s.add('extrude','Extruded involute gear',root,{offset:8},[-15,0,5],{matrix:rotateX(-Math.PI/2,[-15,0,5])});
  s.add('gear','20 tooth module 2 profile',gear,{teeth:20,module:2,'bore diameter':8,'angle approximation':24});s.paint(gear,steel);
  const pulley=s.add('extrude','GT2 pulley',root,{offset:12},[60,0,5],{matrix:rotateX(-Math.PI/2,[60,0,5])});
  s.add('pulley','GT2 24 tooth profile',pulley,{profile:'GT2',teeth:24,'bore diameter':6,'angle approximation':24});s.paint(pulley,copper);
  const lathe=s.add('lathe','Lathed toroidal seal',root,{angle:360},[115,5,10]);s.paint(lathe,dark);
  s.add('spline','Lathe radial profile',lathe,{},[0,0,0],{data:ring(4,18)});
  const sweep=s.add('sweep','Routed sweep tube',root,{movement:'tangent'},[-100,12,100]);s.paint(sweep,copper);
  s.add('spline','Sweep section',sweep,{},[0,0,0],{data:ring(3)});
  const path=cage(18);path.vertices={v0:[0,0,0],v1:[65,15,45],v2:[110,8,45]};
  segment(path,'v0','v1',[0,0,22],[-20,0,0]);segment(path,'v1','v2',[16,0,0],[-12,0,0]);
  s.add('spline','Sweep centreline',sweep,{},[0,0,0],{data:path});
  const cut=s.add('boolean','Boolean pierced bracket',root,{op:'subtract'},[100,0,70]);s.paint(cut,steel);
  s.paint(s.add('cube','Boolean plate operand',cut,{'size x':45,'size y':12,'size z':38}),steel);
  s.add('cylinder','Boolean through bore',cut,{diameter:16,height:25,'angle approximation':24},[22,-5,19]);
  const unite=s.add('unite','Unite overlapping blocks',root,{resolution:16,smoothing:0,optimize:0,fast:true},[165,0,75]);s.paint(unite,copper);
  s.paint(s.add('cube','Unite block A',unite,{'size x':24,'size y':18,'size z':22}),copper);
  s.paint(s.add('cube','Unite block B',unite,{'size x':20,'size y':12,'size z':22},[14,10,0]),copper);
  const sym=s.add('symmetry','Symmetric mounting lugs',root,{X:true,Y:false,Z:false},[-120,0,60]);s.paint(sym,steel);
  s.add('cube','Lug half',sym,{'size x':12,'size y':18,'size z':20},[8,0,0]);
  for(const [i,a] of [15,44,80].entries())s.paint(s.add('mesh','Crease coupon '+a,root,{},[-150+i*105,1,-45],
    {mesh:foldedCoupon(),authoring:authored({creaseAngle:a})}),i===1?copper:steel);
  s.light();s.camera('Assembly overview',[385,300,450],[15,20,40],{span:240});
  return s;
}

function splineScene() {
  const s=builder(SCENE_FILES[1],'Spline industrial enclosure',
    'Twelve curved roof/wall cells, analytic G1 roof joins, hard roof-to-wall seam, one loose span, two material cell selections, two Morph poses, and a separate QuadPatch-tagged calibration block. Binary Web masks and native cell selections are deliberately both authored; the validator must detect any loss.');
  const steel=s.material('Blue anodized shell',{h:208,s:62,l:42,metal:65,rough:32});
  const amber=s.material('Amber cell selection',{h:38,s:88,l:56,metal:20,rough:40});
  const pale=s.material('Pale cell selection',{h:190,s:12,l:83,metal:30,rough:28});
  const root=s.add('group','Industrial enclosure');
  const d=industrialCage(),patch=s.add('spline_patch','G1 enclosure with dangling service span',root,
    {mode:'cad',subdivision:6,'auto lod':false},[0,0,0],{data:d});
  s.paint(patch,steel);
  // CAD sampling at angle=18 yields two triangles per straight-X/curved-Z
  // roof strip on this gently curved cage. The independent validator checks
  // that masks address existing generated faces and records preservation.
  const ma=Uint8Array.from([0x0f,0x00,0x00]),mb=Uint8Array.from([0x00,0xf0,0x00]);
  s.paint(patch,amber,ma);s.paint(patch,pale,mb);
  patch.authoring=authored({
    cellMasks:[{material:amber.uid,cells:[0,1]},{material:pale.uid,cells:[6,7]}],
    tags:[{kind:'morph',uid:id(s.file+'/morph'),domain:'spline',active:'lift',
      params:{mode:'Solve',Lift:0,Taper:0},reference:structuredClone(d),
      poses:[
        {id:'lift',name:'Lift',weight:0,min:0,max:100,nativeCurves:false,interpolation:'Linear',
          deltas:[['v:v5',[0,8,0]],['v:v6',[0,8,0]],['v:v9',[0,8,0]],['v:v10',[0,8,0]]]},
        {id:'taper',name:'Taper',weight:0,min:0,max:100,nativeCurves:false,interpolation:'Linear',
          deltas:[['v:v5',[4,0,0]],['v:v6',[-4,0,0]],['v:v9',[4,0,0]],['v:v10',[-4,0,0]]]},
      ]}],
  });
  const block=s.add('mesh','QuadPatch calibration block',root,{},[165,0,20],{mesh:boxMesh(35,42,38)});
  block.authoring=authored({tags:[{kind:'quad_patch',uid:quadTagId(block.hash),params:{cells:24}}]});
  s.paint(block,pale);
  s.paint(s.add('cube','Enclosure display base',root,{'size x':235,'size y':5,'size z':140},[-15,-5,-25]),steel);
  s.light();s.camera('Enclosure overview',[265,180,285],[92,28,30],{span:170});
  s.expectations={patch:patch.hash,cageVertices:21,cageSegments:32,filledCells:12,danglingEdges:1};
  return s;
}

function lightingScene() {
  const s=builder(SCENE_FILES[2],'Materials and lighting gallery',
    '3 x 3 PBR roughness/metallic lattice, closed and thin SmartGlass, wax SmartSSS, the same embedded RGBA map in Cutout and Blend, plus default/off environment cameras. Light fixtures: analytic directional, finite point-like emissive sphere, baffled emissive spot, rectangular area emitter. The last three are real emitting geometry; four shared analytic light enums do not exist in this revision. Native emissive NEE is not implemented.');
  const root=s.add('group','Material calibration gallery');
  const neutral=s.material('Neutral backdrop',{l:38,rough:85});
  s.paint(s.add('cube','Gallery platform',root,{'size x':620,'size y':12,'size z':420},[-70,-12,-60]),neutral);
  for(const [row,m] of [0,50,100].entries())for(const [col,r] of [5,45,90].entries()){
    const mat=s.material('PBR rough '+r+' metallic '+m,{h:32,s:35,l:63,rough:r,metal:m});
    s.paint(s.add('sphere','PBR R'+r+' M'+m,root,{diameter:48,'angle approximation':22},[col*82,24,row*85]),mat);
  }
  const glass=s.material('SmartGlass IOR 1.5',{h:195,s:25,l:96,rough:2,opac:100,ior:1.5});
  const wax=s.material('SmartSSS wax 4.5 mm',{h:25,s:65,l:62,rough:35,ior:1.42,sss:85,sssRadius:4.5});
  s.paint(s.add('sphere','Closed SmartGlass',root,{diameter:54,'angle approximation':20},[300,27,0]),glass);
  s.paint(s.add('sphere','Closed SmartSSS',root,{diameter:54,'angle approximation':20},[385,27,0]),wax);
  const sheet=s.add('mesh','Thin SmartGlass sheet',root,{},[270,0,85],{mesh:planeMesh(65,65)});s.paint(sheet,glass);
  const texture={uid:id(s.file+'/alpha-ramp'),bytes:alphaPNG()};s.assets.push(texture);
  for(const [i,mode] of [2,3].entries()){
    const mat=s.material(mode===2?'Binary cutout 50 percent':'Soft alpha blend',{l:100,alphaMode:mode,alphaCutoff:50,opacityChannel:3});
    // Base-color alpha alone: the ramp is coverage, not scalar glass opacity.
    mat.maps[0]=texture.uid;
    const n=s.add('mesh',mode===2?'Cutout alpha card':'Soft alpha card',root,{},[270+i*92,0,190],{mesh:planeMesh(70,80)});
    s.paint(n,mat);s.uv(n,[0,0,1,0,1,1,0,0,1,1,0,1]);
  }
  const emitter=s.material('Neutral emissive source',{h:45,s:10,l:90,emm:500,rough:50});
  const housing=s.material('Spot matte black housing',{l:6,rough:100});
  s.paint(s.add('sphere','Point-like emissive sphere',root,{diameter:12,'angle approximation':25},[225,130,45]),emitter);
  const area=s.add('mesh','Rectangular area emitter',root,{},[50,190,75],
    {mesh:planeMesh(95,65),matrix:rotateX(Math.PI/2,[50,190,75])});s.paint(area,emitter);
  s.paint(s.add('tube','Geometric spot open baffle',root,{'outer diameter':44,'inner diameter':36,height:55,'angle approximation':22},
    [425,145,190],{matrix:rotateX(Math.PI,[425,200,190])}),housing);
  s.paint(s.add('cylinder','Geometric spot emissive disk',root,{diameter:34,height:2,'angle approximation':22},[425,196,190]),emitter);
  s.paint(s.add('cylinder','Geometric spot opaque back cap',root,{diameter:44,height:2,'angle approximation':22},[425,200,190]),housing);
  s.light();
  s.camera('Gallery default environment',[700,440,700],[225,55,110],{span:380,renderer:'Path tracer'});
  s.camera('Gallery environment off',[700,440,700],[225,55,110],{span:380,renderer:'Path tracer',environment:'off',active:false});
  s.expectations={pbrGrid:9,lightRepresentations:['directional','emissive-sphere','baffled-emissive-disk','emissive-area']};
  return s;
}

function bezierTrack(base, rows) {
  return {kind:'number',dimensions:3,base,keys:rows.map(([frame,value,handle])=>[frame,
    {v:value,axes:[0,1,2],interp:'soft',modes:['soft','soft','soft'],
      auto:[false,false,false],tin:[12,12,12],hin:vmul(handle,-1),tout:[12,12,12],hout:handle}])};
}
function controlsSource(target) {
  return [
    'export function activate(ctx) {',
    '  ctx.control.register(({document,root}) => {',
    '    const panel=document.createElement("section");',
    '    const title=document.createElement("h3");title.textContent="Golden motion controls";panel.append(title);',
    '    const label=document.createElement("label");label.textContent="Timeline frame ";',
    '    const slider=document.createElement("input");slider.type="range";slider.min="0";slider.max="120";slider.step="1";slider.value="0";',
    '    const status=document.createElement("output");status.textContent="0";',
    '    let next=null,busy=false;',
    '    async function seek(frame){next=frame;if(busy)return;busy=true;try{while(next!==null){const value=next;next=null;await ctx.call("animation.seek",{frame:value});status.textContent=String(value);}}catch(error){status.textContent=error.message;}finally{busy=false;}}',
    '    slider.oninput=()=>seek(+slider.value);label.append(slider,status);panel.append(label);',
    '    const reset=document.createElement("button");reset.textContent="Reset to frame 0";reset.onclick=()=>{slider.value="0";seek(0);};panel.append(reset);',
    '    const target=document.createElement("p");target.textContent="Bezier carrier: '+target+'";panel.append(target);',
    '    root.append(panel);return ()=>panel.remove();',
    '  });',
    '}',
  ].join('\n');
}
function animationScene() {
  const s=builder(SCENE_FILES[3],'Animation and physics',
    'Bezier hierarchy and animated camera, explicit tangent handles, Target +X constraint, dual-authored Web PLA/native PointDeform, XPBD with pinned cage vertices and a visible ground-plane collider, and Scene Control widgets. Frame zero is the rest pose. Native currently loses Web PLA vectors on export; gravity/damping units differ. The strict validator must report the channel loss.');
  const mat=s.material('Motion blue',{h:205,s:65,l:52,rough:45});
  const accent=s.material('Deformation orange',{h:30,s:90,l:58,rough:50});
  const ground=s.material('Ground collider',{h:210,s:8,l:28,rough:90});
  const root=s.add('group','Animation laboratory');
  const carrier=s.add('group','Bezier carrier',root);
  carrier.authoring=authored({animation:[['position',bezierTrack([0,0,0],[
    [0,[0,0,0],[20,12,0]],[60,[110,35,0],[20,0,12]],[120,[0,0,0],[-20,-12,0]],
  ])]]});
  const arm=s.add('cube','Target constrained arm',carrier,{'size x':60,'size y':10,'size z':14},[0,45,0]);s.paint(arm,mat);
  s.add('target','Arm aim Target',root,{object:arm.hash},[175,75,35]);
  const child=s.add('cube','Animated child vane',carrier,{'size x':24,'size y':34,'size z':5},[15,65,20]);s.paint(child,accent);
  child.authoring=authored({animation:[['rotation',bezierTrack([0,0,0],[
    [0,[0,0,0],[0,20,0]],[60,[0,90,25],[0,15,0]],[120,[0,0,0],[0,-20,0]],
  ])]]});
  const d=heightGrid(2,2,30,()=>30,()=>0,()=>0);
  const points=s.add('spline_patch','PointDeform diaphragm',root,{mode:'organic',subdivision:6,'auto lod':false},[-80,0,70],{data:d});s.paint(points,accent);
  const base=d.vertices.v4.slice(),end=vadd(base,[0,25,0]);
  // PointDeformTrack evaluates linearly in Native. Match it in Web; explicit
  // Bezier handles remain exercised on the carrier, vane and camera tracks.
  points.authoring=authored({animation:[['pla:v4',{kind:'number',dimensions:3,base,
    keys:[[0,base],[60,end],[120,base]].map(([frame,v])=>[frame,
      {v,axes:[0,1,2],interp:'hard',modes:['hard','hard','hard'],auto:[false,false,false]}]),
  }]]});
  s.global.pointTracks=[{target:points.hash,isSpline:true,keys:[0,60,120].map(frame=>({
    frame,interp:1,positions:Object.entries(d.vertices).flatMap(([key,p])=>key==='v4'&&frame===60?end:p),
  }))}];
  const cloth=heightGrid(3,2,25,(x,z)=>95-z*.85,()=>0,()=>-.85);
  const physics=s.add('spline_patch','XPBD suspended strip',root,{mode:'organic',subdivision:6,'auto lod':false},[90,0,80],{data:cloth});s.paint(physics,mat);
  physics.authoring=authored({physics:{version:1,enabled:true,defaultMass:1,gravity:[0,-9.81,0],
    damping:.985,stiffness:.95,bendStiffness:.35,followStiffness:.06,substeps:6,groundY:0,
    masses:Object.fromEntries(Object.keys(cloth.vertices).map((v,i)=>[v,i<4?0:1])),colliders:[]}});
  s.paint(s.add('cube','XPBD ground plane visual',root,{'size x':340,'size y':8,'size z':230},[-110,-8,-25]),ground);
  const camera=s.camera('Animated laboratory camera',[360,250,380],[55,45,55],{span:270});
  camera.authoring=authored({animation:[['position',bezierTrack([360,250,380],[
    [0,[360,250,380],[-30,0,20]],[60,[260,250,430],[-20,0,-10]],[120,[360,250,380],[30,0,-20]],
  ])]]});
  s.add('target','Animated camera Target',root,{object:camera.hash},[55,45,55]);
  s.light();
  const programId=id(s.file+'/controls');
  s.global.authorData={version:1,revision:1,records:[{id:programId,revision:0,name:'Golden controls Web source',
    kind:'source',refs:[],payload:{language:'javascript',text:controlsSource(carrier.hash)}}]};
  // Two runtime sources, one owner-scoped descriptor. The source record's ID
  // prevents Native from inventing an incompatible root JS descriptor.
  root.authoring=authored({authorData:{version:1,revision:1,records:[{
    id:programId,revision:0,name:'Golden controls',kind:'opaque',
    refs:[{kind:'record',owner:'scene',id:programId}],
    payload:{format:'frame.scene-control',version:1,data:{source:0,context:'main',start:'ready'}},
  }]}});
  s.global.programs=[{id:programId,title:'Golden controls Native',enabled:true,
    source:'slider lift 0 100 0 '+carrier.hash+' pos.y Carrier lift\nbutton play animation.play Play\nbutton pause animation.pause Pause',
    widgets:[
      {id:'lift',label:'Carrier lift',kind:'slider',min:0,max:100,step:1,value:0,target:carrier.hash,property:'pos.y',boolVal:false,command:''},
      {id:'play',label:'Play',kind:'button',min:0,max:1,step:1,value:0,target:'',property:'',boolVal:false,command:'animation.play'},
      {id:'pause',label:'Pause',kind:'button',min:0,max:1,step:1,value:0,target:'',property:'',boolVal:false,command:'animation.pause'},
    ]}];
  s.expectations={pointDeform:points.hash,physics:physics.hash,carrier:carrier.hash,animatedCamera:camera.hash};
  return s;
}

function largeScene() {
  const s=builder(SCENE_FILES[4],'10 km floating origin',
    'The datum is exactly (+12500 m,+350 m,-9800 m), stored in millimetres as Float64. A 1 x 0.6 x 0.4 mm CAD detail has nested Cloner + Instance occurrences and a separate 0.025 mm witness strip. Near and distant authored cameras expose precision, pivot and occurrence drift. CPU checks do not qualify GPU rebase precision.');
  const metal=s.material('Micro CAD nickel',{h:195,s:15,l:64,metal:90,rough:25});
  const orange=s.material('25 micron witness',{h:32,s:95,l:55,rough:45});
  const datum=[12_500_000,350_000,-9_800_000];
  const root=s.add('group','Survey datum +12500m +350m -9800m',null,{},datum,{pivot:matrix(.125,.025,.05)});
  const stage=s.add('group','Micrometre mounting stage',root,{},[0,0,0],{pivot:matrix(.25,.125,.05)});
  const part=s.add('cube','1 mm CAD detail',stage,{'size x':1,'size y':.6,'size z':.4});s.paint(part,metal);
  s.paint(s.add('mesh','0.025 mm witness strip',stage,{},[1.1,0,0],{mesh:boxMesh(.025,.6,.4),authoring:authored({creaseAngle:44})}),orange);
  const outer=s.add('cloner','Outer two-row cloner',root,{type:'matrix','count x':1,'count y':1,'count z':2,
    'spacing x':0,'spacing y':0,'spacing z':2,seed:1729});
  const inner=s.add('cloner','Inner three-column cloner',outer,{type:'matrix','count x':3,'count y':1,'count z':1,
    'spacing x':2,'spacing y':0,'spacing z':0,seed:1730});
  s.add('instance','Micro part instance',inner,{object:part.hash},[0,0,0],{pivot:matrix(.125,0,0)});
  s.paint(s.add('cube','Distant survey reference',null,{'size x':1000,'size y':2000,'size z':1000},[0,0,0]),metal);
  const close=s.camera('Micro detail close camera',vadd(datum,[6,4,7]),vadd(datum,[1.5,.3,.5]),{span:5});
  // Keep the near viewport saved in K.camera. On this native revision enabling
  // an object camera at 10 km derives near clipping from its absolute position
  // rather than the eye-to-detail distance (app_frame syncViewportFromCameraEntity).
  // Both authored camera objects remain available for explicit acceptance.
  close.enabled=false;
  s.camera('Distant site overview',[datum[0]+3000,datum[1]+1800,datum[2]+4000],datum,{span:3500,active:false});
  s.light();s.expectations={datum:root.hash,microPart:part.hash,witnessWidthMm:.025,datumMm:datum,occurrences:6};
  return s;
}

function landscapeScene(plants) {
  const s=builder(SCENE_FILES[5],'Organic landscape and metadata',
    'All sixteen canonical plant presets on an 8 x 8 Organic SplinePatch terrain. Each plant root sits exactly on a terrain control point. Plants retain production preset defaults and fixed seeds; geometry and foliage are regenerated. Inspect shared name/visible fields, Web param:seed/param:growth, and Native custom plot fields. Native Plant parameter-field access is currently unsupported.');
  const earth=s.material('Organic terrain',{h:78,s:28,l:35,rough:94});
  const root=s.add('group','Sixteen preset botanical survey');
  const height=(x,z)=>q(200*Math.sin(x/5000)*Math.cos(z/5500));
  const dx=(x,z)=>.04*Math.cos(x/5000)*Math.cos(z/5500);
  const dz=(x,z)=>-200/5500*Math.sin(x/5000)*Math.sin(z/5500);
  const terrain=s.add('spline_patch','Organic survey terrain',root,{mode:'organic',subdivision:6,'auto lod':false},
    [0,0,0],{data:heightGrid(8,8,3500,height,dx,dz)});s.paint(terrain,earth);
  const rootRecord=id(s.file+'/survey'),plantIds=[];
  assert.deepEqual(plants.fields.type,PLANT_PRESETS,'Canonical preset list changed');
  for(const [i,type] of PLANT_PRESETS.entries()){
    const x=3500+(i%4)*7000,z=3500+Math.floor(i/4)*7000;
    const params={...Object.fromEntries(Object.entries(plants.fields).map(([k,v])=>[k,Array.isArray(v)?v[0]:v])),
      ...plants.presets[type],type,detail:'procedural',seed:6139+i,growth:100,'day of year':172};
    const n=s.add('tree','Plot '+String(i+1).padStart(2,'0')+' '+plants.names[type],root,params,[x,height(x,z),z]);
    n.authoring=authored({library:{type:'tree',params:{...params},slots:[]},
      authorData:{version:1,revision:1,records:[{
        id:id(s.file+'/plant-note/'+type),revision:0,name:'Botanical plot '+(i+1),kind:'opaque',
        refs:[{kind:'record',owner:'scene',id:rootRecord},{kind:'field',owner:n.hash,field:'param:seed'}],
        payload:{format:'frame.pro.golden.plot',version:1,data:{preset:type,plot:i+1,seed:params.seed}},
      }]}});
    plantIds.push(n.hash);
  }
  s.global.authorData={version:1,revision:1,records:[{
    id:rootRecord,revision:0,name:'Canonical botanical survey',kind:'opaque',
    refs:plantIds.flatMap(owner=>[{kind:'object',owner},{kind:'field',owner,field:'param:growth'}]),
    payload:{format:'frame.pro.golden.landscape',version:1,data:{seed:6139,presets:[...PLANT_PRESETS],units:'mm'}},
  },{id:id(s.file+'/recipe'),revision:0,name:'Reproduction note',kind:'source',refs:[],
    payload:{language:'text',text:'Production FramePlants presets; seeds 6139..6154; day 172; growth 100. No external assets.'}}]};
  s.global.fields=plantIds.map((owner,i)=>({owner,name:'plot',kind:'string',numVal:0,boolVal:false,strVal:'P'+String(i+1).padStart(2,'0')}));
  s.light();s.camera('Botanical survey overview',[43000,34000,47000],[14000,4500,14000],{span:23000});
  s.expectations={presets:[...PLANT_PRESETS],plantIds,terrain:terrain.hash,terrainCells:64};
  return s;
}

async function encodeScene(s,{H,S,validateAuthoring,validateAuthorData}) {
  const {K,T}=H,records=[],seen=new Set();
  const put=(key,type,value)=>{
    assert(!seen.has(key),'Duplicate HASH address '+key);seen.add(key);records.push({id:key,type,value});
  };
  const field=(owner,key,type,value)=>put(H.address(owner,key),type,value);
  put(K.version,T.uint32,Uint32Array.of(1));put(K.all,T.ids,s.objects.map(n=>n.hash));
  put(K.units,T.bytes,Uint8Array.of(2,2));put(K.parameters,T.value,s.global);
  if(s.global.authorData)validateAuthorData(s.global.authorData);
  if(s.cameraRecord)put(K.camera,T.float64,s.cameraRecord);
  const surfaces=new Set(['mesh','cube','cylinder','tube','sphere','capsule','bolt','nut','washer','spline_patch','extrude','sweep','lathe','boolean','unite']);
  for(const n of s.objects){
    const nativeType=n.type==='infinite'?2:surfaces.has(n.type)?1:0;
    field(n.hash,'type',T.bytes,Uint8Array.of(nativeType));field(n.hash,'name',T.text,n.name);
    if(n.parent)field(n.hash,'parent',T.ids,[n.parent]);
    field(n.hash,'matrix',T.float64,Float64Array.from(n.matrix));
    if(n.pivot)field(n.hash,'pivot',T.float64,Float64Array.from(n.pivot));
    field(n.hash,'flags',T.bytes,Uint8Array.of((n.visible===false?0:1)|(n.enabled===false?0:2)));
    if(shapeTypes.includes(n.type))field(n.hash,'spline',T.bytes,S.encode({type:n.type,params:n.params,...n.data?{data:n.data}:{}}));
    if(n.mesh){field(n.hash,'positions',T.float32,n.mesh.positions);field(n.hash,'indices',T.uint32,n.mesh.indices);}
    if(n.light)field(n.hash,'light',T.float64,Float64Array.from(n.light));
    if(n.authoring){validateAuthoring(n.authoring);field(n.hash,'parameters',T.value,n.authoring);}
    if(n.tags.length)field(n.hash,'tags',T.ids,n.tags.map(t=>t.uid));
  }
  put(K.materials,T.ids,s.materials.map(m=>m.uid));
  if(s.assets.length)put(K.assets,T.ids,s.assets.map(a=>a.uid));
  for(const m of s.materials){
    field(m.uid,'name',T.text,m.name);field(m.uid,'parameters',T.float64,Float64Array.from(m.values));
    field(m.uid,'maps',T.ids,m.maps.map(uid=>uid||K.zero));
  }
  for(const a of s.assets)field(a.uid,'image',T.bytes,a.bytes);
  for(const t of s.tags){
    if(t.material)field(t.uid,'material',T.ids,[t.material]);
    if(t.mask)field(t.uid,'faces',T.bytes,t.mask);
    if(t.uv)field(t.uid,'uv',T.float32,t.uv);
  }
  const parts=[];
  for(const r of records)parts.push((await H.pack(r)).blob);
  return Buffer.from(await new Blob(parts).arrayBuffer());
}

export async function generateProductScenes({write=false,outDir=sceneDir}={}) {
  const codecs=await loadProductionCodecs();
  const source=[cadScene(),splineScene(),lightingScene(),animationScene(),largeScene(),landscapeScene(codecs.plants)];
  const scenes=[];
  for(const scene of source) {
    const bytes=await encodeScene(scene,codecs);
    scenes.push({file:scene.file,scene,bytes,sha256:createHash('sha256').update(bytes).digest('hex')});
  }
  const totalBytes=scenes.reduce((n,s)=>n+s.bytes.length,0);
  assert(totalBytes<=MAX_TOTAL_BYTES,'Fixture budget exceeded: '+totalBytes+' > '+MAX_TOTAL_BYTES);
  // Validate the entire batch before touching any existing golden file.
  if(write){
    await mkdir(outDir,{recursive:true});
    for(const s of scenes)await writeFile(join(outDir,s.file),s.bytes);
  }
  return {scenes,totalBytes};
}

if(process.argv[1]&&resolve(process.argv[1])===fileURLToPath(import.meta.url)){
  const args=process.argv.slice(2);
  if(args.some(a=>a!=='--check'&&!a.startsWith('--out-dir=')))throw Error('Usage: node tests/scenes/generate-pro-product-scenes.mjs [--check] [--out-dir=DIR]');
  const outDir=resolve(args.find(a=>a.startsWith('--out-dir='))?.slice(10)||sceneDir);
  const check=args.includes('--check'),result=await generateProductScenes({write:!check,outDir});
  for(const s of result.scenes){
    if(check)assert.deepEqual(await readFile(join(outDir,s.file)),s.bytes,'Golden bytes changed: '+s.file);
    console.log(JSON.stringify({file:s.file,bytes:s.bytes.length,sha256:s.sha256,objects:s.scene.objects.length,materials:s.scene.materials.length,status:check?'MATCH':'GENERATED'}));
  }
  console.log(JSON.stringify({totalBytes:result.totalBytes,budget:MAX_TOTAL_BYTES,scenes:result.scenes.length}));
}

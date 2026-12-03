import {writeFile} from 'node:fs/promises';
import {launch,ready} from '../../tools/browser.mjs';

const outPath=new URL('./spline-surface-zoo.hash',import.meta.url);
const headless=process.env.FRAME_HEADLESS!=='0';

const session=await launch({headless});
const {page}=session;
const pageErrors=[];
page.on('pageerror',e=>pageErrors.push(e.stack||e.message));

try{
  await ready(page);
  await page.evaluate(()=>{
    window.__gpuErrors=[];
    frameEngine.renderer.device.addEventListener('uncapturederror',e=>window.__gpuErrors.push(e.error.message));
    frameEngine.renderer.device.pushErrorScope('validation');
  });

  const result=await page.evaluate(async()=>{
    const tBuildStart=performance.now();
    await frameAI.call('scene.new');

    // Helper: create distinct readable satin materials per zoo category
    async function mkMat(name,h,s,l,rough=28,metal=12){
      return (await frameAI.call('material.create',{name,params:{h,s,l,rough,metal}})).uid;
    }
    const matPrim=await mkMat('Zoo_Primitives_SteelBlue',212,48,58,24,25);
    const matHardware=await mkMat('Zoo_Hardware_Chrome',215,12,72,18,75);
    const matExtrude=await mkMat('Zoo_Extrude_Amber',34,76,54,28,15);
    const matLathe=await mkMat('Zoo_Lathe_Coral',10,68,56,22,10);
    const matSweep=await mkMat('Zoo_Sweep_Emerald',154,54,46,24,15);
    const matPatch=await mkMat('Zoo_Patch_Violet',268,52,58,25,10);
    const matBool=await mkMat('Zoo_Boolean_Crimson',346,66,52,22,20);
    const matMega=await mkMat('Zoo_MegaSurface_Teal',184,54,48,20,18);
    const matNasty=await mkMat('Zoo_Nasty_Chartreuse',74,72,50,22,22);

    // Checkerboard UV texture for textured spline_patch verification
    async function makeCheckerBase64(size=512){
      const c=new OffscreenCanvas(size,size),ctx=c.getContext('2d');
      const cells=8,step=size/cells;
      for(let y=0;y<cells;y++)for(let x=0;x<cells;x++){
        const hi=(x+y)&1;
        ctx.fillStyle=hi?'#f2f5fa':'#2a4a78';
        ctx.fillRect(x*step,y*step,step,step);
      }
      ctx.strokeStyle='#ff6b35';ctx.lineWidth=6;ctx.strokeRect(3,3,size-6,size-6);
      ctx.fillStyle='#ff6b35';ctx.font='bold 44px monospace';ctx.fillText('UV 0..1',24,60);
      const blob=await c.convertToBlob({type:'image/png'});
      const bytes=new Uint8Array(await blob.arrayBuffer());
      let bin='';for(let i=0;i<bytes.length;i+=32768)bin+=String.fromCharCode(...bytes.subarray(i,i+32768));
      return btoa(bin);
    }
    const matUV=await mkMat('Zoo_Patch_UV_Checker',0,0,85,30,5);
    await frameAI.call('material.texture',{material:matUV,slot:'baseColor',base64:await makeCheckerBase64(512)});

    async function mkGroup(name){
      return (await frameAI.call('scene.create',{type:'group',name})).hash;
    }
    async function place(hash,pos,rot=null,scaleMul=null){
      const args={ids:[hash],position:pos};
      if(rot)args.rotation=rot;
      if(scaleMul){
        const insp=(await frameAI.call('scene.inspect')).objects.find(o=>o.hash===hash);
        const b=insp?.bounds;
        if(b){
          const sx=(b.max[0]-b.min[0])*scaleMul,sy=(b.max[1]-b.min[1])*scaleMul,sz=(b.max[2]-b.min[2])*scaleMul;
          if(sx>0&&sy>0&&sz>0)args.size=[sx,sy,sz];
        }
      }
      await frameAI.call('transform.apply',args);
    }
    async function assign(hash,matUid){
      await frameAI.call('material.assign',{id:hash,material:matUid});
    }
    const I16=new Float64Array([1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]);
    async function makeSpline(name,data,parent=null){
      const sp=await frameAI.call('scene.create',{type:'spline',name,...parent?{parent}:{}});
      frameEngine.pluginSetLocal(sp.hash,I16);
      frameEngine.pluginSetPivot(sp.hash,I16);
      await frameAI.call('spline.replace',{id:sp.hash,data});
      return sp.hash;
    }

    // Spline data builder helper
    function cageBuilder(angle=10){
      const vertices={},segments={},sequences=[];
      let vid=0,sid=0,qid=0;
      const v=(x,y,z,id)=>{const k=id||('v'+(++vid));vertices[k]=[x,y,z];return k;};
      const e=(a,b,ha=[0,0,0],hb=[0,0,0],opts={})=>{
        const id='s'+(++sid),seq='q'+(++qid);
        segments[id]={id,a,b,ha:ha.slice(),hb:hb.slice(),sequence:seq,...opts};
        sequences.push({id:seq,closed:false,first:a,segments:[id]});
        return id;
      };
      const chain=(pts,handles,closed=false,opts={})=>{
        const seq='q'+(++qid),ids=[];
        const vIds=pts.map(p=>typeof p==='string'?p:v(p[0],p[1],p[2]));
        const count=closed?vIds.length:vIds.length-1;
        for(let i=0;i<count;i++){
          const a=vIds[i],b=vIds[(i+1)%vIds.length];
          const [ha,hb]=handles?.[i]||[[0,0,0],[0,0,0]];
          const id='s'+(++sid);
          segments[id]={id,a,b,ha:ha.slice(),hb:hb.slice(),sequence:seq,...opts};
          ids.push(id);
        }
        sequences.push({id:seq,closed,first:vIds[0],segments:ids});
        return {vIds,ids};
      };
      const circleLoop=(cx,cy,cz,r,plane='xz',reverse=false)=>{
        const K=0.5522847498307936*r;
        const pts=[],h=[];
        for(let i=0;i<4;i++){
          const ang=(reverse?-1:1)*i*Math.PI/2;
          const c=Math.cos(ang),s=Math.sin(ang);
          const dir=reverse?-1:1;
          if(plane==='xz')pts.push([cx+r*c,cy,cz+r*s]);
          else if(plane==='xy')pts.push([cx+r*c,cy+r*s,cz]);
          else pts.push([cx,cy+r*c,cz+r*s]);
          const tx=-dir*s*K,ty=dir*c*K;
          if(plane==='xz')h.push([tx,0,ty]);
          else if(plane==='xy')h.push([tx,ty,0]);
          else h.push([0,tx,ty]);
        }
        const pairs=pts.map((_,i)=>[h[i],h[(i+1)%4].map(x=>-x)]);
        return chain(pts,pairs,true,{soft:true});
      };
      const build=()=>({version:2,approximation:{angle},next:Math.max(vid,sid,qid)+2,vertices,segments,sequences,freeHandles:{}});
      return {v,e,chain,circleLoop,build,vertices,segments};
    }

    // =========================================================================
    // ROW 1 (Z = -400): ALL PARAMETRIC PRIMITIVES + HARDWARE
    // =========================================================================
    const gPrim=await mkGroup('01_Primitives');
    const row1Z=-400;
    const primSpecs=[
      ['Cube','cube',{'size x':100,'size y':100,'size z':100},matPrim,1],
      ['Sphere','sphere',{diameter:120,'angle approximation':10},matPrim,1],
      ['Cylinder','cylinder',{diameter:100,height:130,'angle approximation':10},matPrim,1],
      ['Tube','tube',{'outer diameter':110,'inner diameter':60,height:120,'angle approximation':10},matPrim,1],
      ['Capsule','capsule',{diameter:90,'cylinder height':70,'total height':170,'angle approximation':10},matPrim,1],
      ['Nut_Flange_M16','nut',{type:'flange',size:'M16','angle approximation':12},matHardware,2.5],
      ['Washer_Spring_DIN127A','washer',{type:'DIN 127A',size:'M16','angle approximation':12},matHardware,3.0],
      ['Bolt_DIN912_M16','bolt',{type:'DIN 912',size:'M16',length:35,'angle approximation':14},matHardware,2.2]
    ];
    for(let i=0;i<primSpecs.length;i++){
      const [name,type,params,mat,sc]=primSpecs[i];
      const o=await frameAI.call('scene.create',{type,name,parent:gPrim,params});
      await assign(o.hash,mat);
      await place(o.hash,[-700+i*200,0,row1Z],null,sc!==1?sc:null);
    }

    // =========================================================================
    // ROW 2 (Z = -120): EXTRUDE (TEXT, GEAR, PULLEY, NESTED HOLES + FILLETS)
    // =========================================================================
    const gExt=await mkGroup('02_Extrude');
    const row2Z=-120;

    // 2.1 Text "FRAME" (letters with holes + sharp & smooth curves)
    const txtProf=await frameAI.call('scene.create',{type:'text',name:'Profile_Text_FRAME',params:{text:'FRAME','angle approximation':12}});
    const extText=await frameAI.call('scene.create',{type:'extrude',name:'Extrude_Text_FRAME',parent:gExt,inputs:[txtProf.hash],params:{offset:22,'start cap':true,'end cap':true}});
    await assign(extText.hash,matExtrude);
    await place(extText.hash,[-660,0,row2Z]);

    // 2.2 Gear with bore hole
    const gearProf=await frameAI.call('scene.create',{type:'gear',name:'Profile_Gear',params:{teeth:16,module:4,'bore diameter':22,'angle approximation':12}});
    const extGear=await frameAI.call('scene.create',{type:'extrude',name:'Extrude_Gear',parent:gExt,inputs:[gearProf.hash],params:{offset:24,'start cap':true,'end cap':true}});
    await assign(extGear.hash,matExtrude);
    await place(extGear.hash,[-160,0,row2Z]);

    // 2.3 Pulley GT2 with bore hole
    const pulProf=await frameAI.call('scene.create',{type:'pulley',name:'Profile_Pulley_GT2',params:{profile:'GT2',teeth:40,'bore diameter':16,'angle approximation':12}});
    const extPul=await frameAI.call('scene.create',{type:'extrude',name:'Extrude_Pulley_GT2',parent:gExt,inputs:[pulProf.hash],params:{offset:14,'start cap':true,'end cap':true}});
    await assign(extPul.hash,matExtrude);
    await place(extPul.hash,[140,0,row2Z],null,2.4);

    // 2.4 Custom nested-holes plate (rounded outer loop + 2 inner holes: circle + square) + round/flat fillets!
    const bPlate=cageBuilder(10);
    bPlate.circleLoop(0,0,0,65,'xz',false);
    bPlate.circleLoop(-22,0,0,16,'xz',true);
    bPlate.chain([[12,0,-14],[38,0,-14],[38,0,14],[12,0,14]],null,true);
    const plateProf=await makeSpline('Profile_NestedHoles',bPlate.build());
    const extPlate=await frameAI.call('scene.create',{type:'extrude',name:'Extrude_NestedHoles_Fillets',parent:gExt,inputs:[plateProf],params:{offset:28,'start cap':true,'end cap':true,'start fillet':4,'start fillet type':'round','end fillet':3,'end fillet type':'flat'}});
    await assign(extPlate.hash,matExtrude);
    await place(extPlate.hash,[420,0,row2Z]);

    // =========================================================================
    // ROW 3 (Z = +160): LATHE (VASE POLE, CONE POLE, TORUS 240° CAPS, DOME 180°, GOBLET)
    // =========================================================================
    const gLathe=await mkGroup('03_Lathe');
    const row3Z=160;

    // 3.1 Smooth S-curve vase touching Y-axis at bottom (smoothApex pole!) + open rim at top
    const bVase=cageBuilder(10);
    bVase.chain(
      [[0,0,0],[46,24,0],[24,78,0],[44,125,0]],
      [
        [[30,0,0],[0,-18,0]],
        [[0,22,0],[0,-22,0]],
        [[0,18,0],[-14,-10,0]]
      ],
      false,{soft:true}
    );
    const vaseProf=await makeSpline('Profile_Lathe_Vase',bVase.build());
    const latheVase=await frameAI.call('scene.create',{type:'lathe',name:'Lathe_Vase_360_Pole',parent:gLathe,inputs:[vaseProf],params:{angle:360}});
    await assign(latheVase.hash,matLathe);
    await place(latheVase.hash,[-560,0,row3Z]);

    // 3.2 Sharp Cone + Cylinder base (straight meridians to pole -> outer=[9,1,1] + quadRuled!)
    const bCone=cageBuilder(10);
    bCone.chain([[0,0,0],[55,0,0],[55,35,0],[0,130,0]],null,false);
    const coneProf=await makeSpline('Profile_Lathe_Cone',bCone.build());
    const latheCone=await frameAI.call('scene.create',{type:'lathe',name:'Lathe_Cone_360_Ruled',parent:gLathe,inputs:[coneProf],params:{angle:360}});
    await assign(latheCone.hash,matLathe);
    await place(latheCone.hash,[-280,0,row3Z]);

    // 3.3 Partial Torus 240° with 2 planar end caps
    const bTorus=cageBuilder(10);
    bTorus.circleLoop(52,55,0,24,'xy',false);
    const torusProf=await makeSpline('Profile_Lathe_Torus',bTorus.build());
    const latheTorus=await frameAI.call('scene.create',{type:'lathe',name:'Lathe_Torus_240_Caps',parent:gLathe,inputs:[torusProf],params:{angle:240}});
    await assign(latheTorus.hash,matLathe);
    await place(latheTorus.hash,[0,0,row3Z]);

    // 3.4 Half-Dome 180° (curved pole + planar cut cap)
    const bDome=cageBuilder(10);
    const R=60,K=0.5522847498307936*R;
    bDome.chain([[0,R,0],[R,0,0],[0,0,0]],[[[K,0,0],[0,K,0]],[[0,0,0],[0,0,0]]],false,{soft:true});
    const domeProf=await makeSpline('Profile_Lathe_Dome',bDome.build());
    const latheDome=await frameAI.call('scene.create',{type:'lathe',name:'Lathe_HalfDome_180',parent:gLathe,inputs:[domeProf],params:{angle:180}});
    await assign(latheDome.hash,matLathe);
    await place(latheDome.hash,[280,0,row3Z]);

    // 3.5 Goblet with mixed hard/soft profile corners + closed bottom & top stem
    const bGob=cageBuilder(10);
    bGob.chain(
      [[0,0,0],[38,0,0],[38,8,0],[10,16,0],[10,62,0],[46,98,0],[38,140,0]],
      [
        [[0,0,0],[0,0,0]],
        [[0,0,0],[0,0,0]],
        [[-14,2,0],[0,-6,0]],
        [[0,0,0],[0,0,0]],
        [[18,8,0],[0,-18,0]],
        [[0,18,0],[6,-14,0]]
      ],
      false
    );
    const gobProf=await makeSpline('Profile_Lathe_Goblet',bGob.build());
    const latheGob=await frameAI.call('scene.create',{type:'lathe',name:'Lathe_Goblet_Mixed',parent:gLathe,inputs:[gobProf],params:{angle:360}});
    await assign(latheGob.hash,matLathe);
    await place(latheGob.hash,[560,0,row3Z]);

    // =========================================================================
    // ROW 4 (Z = +440): SWEEP (STRAIGHT, 3D S-CURVE, HELIX, PARALLEL, CLOSED LOOP)
    // =========================================================================
    const gSweep=await mkGroup('04_Sweep');
    const row4Z=440;

    // 4.1 Smooth 90° circular pipe elbow (circle profile swept along 90° quarter-circle arc!)
    const pCirc1=await frameAI.call('scene.create',{type:'circle',name:'Sweep_Prof_Circle1',params:{diameter:38,'angle approximation':10}});
    const pLine1=await makeSpline('Sweep_Path_Elbow90',(()=>{
      const b=cageBuilder(10);
      const r=95,k=0.55228475*r;
      b.chain([[0,0,-45],[0,r,r-45]],[[[0,k,0],[0,0,-k]]],false,{soft:true});
      return b.build();
    })());
    const swStraight=await frameAI.call('scene.create',{type:'sweep',name:'Sweep_Elbow_90',parent:gSweep,inputs:[pCirc1.hash,pLine1],params:{movement:'tangent'}});
    await assign(swStraight.hash,matSweep);
    await place(swStraight.hash,[-600,40,row4Z]);

    // 4.2 Strong 3D S-curve tangent sweep with rounded-square profile (tests RMF + arcMap!)
    const pSquircle=await makeSpline('Sweep_Prof_Squircle',(()=>{
      const b=cageBuilder(10);
      b.chain(
        [[-14,-14,0],[14,-14,0],[14,14,0],[-14,14,0]],
        [[[9,-6,0],[-9,-6,0]],[[6,9,0],[6,-9,0]],[[-9,6,0],[9,6,0]],[[-6,-9,0],[-6,9,0]]],
        true,{soft:true}
      );
      return b.build();
    })());
    const pSCurve=await makeSpline('Sweep_Path_3D_SCurve',(()=>{
      const b=cageBuilder(10);
      b.chain(
        [[0,0,-75],[35,65,0],[-35,125,75]],
        [[[55,10,20],[-20,-25,-30]],[[20,25,30],[-55,10,-20]]],
        false,{soft:true}
      );
      return b.build();
    })());
    const swSCurve=await frameAI.call('scene.create',{type:'sweep',name:'Sweep_3D_SCurve_Tangent',parent:gSweep,inputs:[pSquircle,pSCurve],params:{movement:'tangent'}});
    await assign(swSCurve.hash,matSweep);
    await place(swSCurve.hash,[-300,20,row4Z]);

    // 4.3 Helix coil sweep (long twisted path!)
    const pCircH=await makeSpline('Sweep_Prof_HelixWire',(()=>{const b=cageBuilder(12);b.circleLoop(0,0,0,7,'xy');return b.build();})());
    const pHelix=await frameAI.call('scene.create',{type:'helix',name:'Sweep_Path_Helix',params:{'start diameter':85,'end diameter':55,pitch:34,turns:3,'angle approximation':12}});
    const swHelix=await frameAI.call('scene.create',{type:'sweep',name:'Sweep_Helix_Spring',parent:gSweep,inputs:[pCircH,pHelix.hash],params:{movement:'tangent'}});
    await assign(swHelix.hash,matSweep);
    await place(swHelix.hash,[0,10,row4Z]);

    // 4.4 Parallel sweep with L-bracket profile along 3D arch
    const pL=await makeSpline('Sweep_Prof_L',(()=>{
      const b=cageBuilder(10);
      b.chain([[0,0,0],[28,0,0],[28,8,0],[8,8,0],[8,28,0],[0,28,0]],null,true);
      return b.build();
    })());
    const pArch=await makeSpline('Sweep_Path_Arch',(()=>{
      const b=cageBuilder(10);
      b.chain([[0,0,-65],[0,85,0],[0,0,65]],[[[0,50,10],[0,0,-35]],[[0,0,35],[0,50,-10]]],false,{soft:true});
      return b.build();
    })());
    const swParallel=await frameAI.call('scene.create',{type:'sweep',name:'Sweep_Parallel_Arch',parent:gSweep,inputs:[pL,pArch],params:{movement:'parallel'}});
    await assign(swParallel.hash,matSweep);
    await place(swParallel.hash,[300,10,row4Z]);

    // 4.5 Closed 3D loop (pringle/saddle ring sweep!)
    const pOval=await makeSpline('Sweep_Prof_Oval',(()=>{
      const b=cageBuilder(10);
      const kx=0.55228475*14,ky=0.55228475*8;
      b.chain([[14,0,0],[0,8,0],[-14,0,0],[0,-8,0]],[[[0,ky,0],[kx,0,0]],[[-kx,0,0],[0,ky,0]],[[0,-ky,0],[-kx,0,0]],[[kx,0,0],[0,-ky,0]]],true,{soft:true});
      return b.build();
    })());
    const pLoop3D=await makeSpline('Sweep_Path_Closed3D',(()=>{
      const b=cageBuilder(10);
      const r=55,kr=0.55228475*r;
      b.chain(
        [[r,22,0],[0,-22,r],[-r,22,0],[0,-22,-r]],
        [
          [[0,-18,kr],[kr,18,0]],
          [[-kr,18,0],[0,-18,kr]],
          [[0,-18,-kr],[-kr,18,0]],
          [[kr,18,0],[0,-18,-kr]]
        ],
        true,{soft:true}
      );
      return b.build();
    })());
    const swLoop=await frameAI.call('scene.create',{type:'sweep',name:'Sweep_Closed3D_Saddle',parent:gSweep,inputs:[pOval,pLoop3D],params:{movement:'tangent'}});
    await assign(swLoop.hash,matSweep);
    await place(swLoop.hash,[600,45,row4Z]);

    // =========================================================================
    // ROW 5 (Z = +740): SPLINE_PATCH ZOO (2/3/4/5-SIDED, TWISTED, SEAMS, MIXED, CAP+HOLE, UV)
    // =========================================================================
    const gPatch=await mkGroup('05_SplinePatch_Zoo');
    const row5Z=740;
    let pIdx=0;
    const patchPos=()=>[-760+(pIdx++)*190,0,row5Z];

    // 5.1 2-sided Digon lens
    const spDigon=await makeSpline('Cage_2Sided_Digon',(()=>{
      const b=cageBuilder(10);
      const v0=b.v(-60,15,0),v1=b.v(60,15,0);
      b.e(v0,v1,[40,42,52],[-40,42,52],{soft:true});
      b.e(v1,v0,[-40,42,-52],[40,42,-52],{soft:true});
      return b.build();
    })());
    const pDigon=await frameAI.call('scene.create',{type:'spline_patch',name:'Patch_2Sided_Digon',parent:gPatch,inputs:[spDigon]});
    await assign(pDigon.hash,matPatch);await place(pDigon.hash,patchPos());

    // 5.2 3-sided Spherical Octant (exact 90° spherical arcs!)
    const spOct=await makeSpline('Cage_3Sided_SphericalOctant',(()=>{
      const b=cageBuilder(10);
      const r=95,k=0.5522847498307936*r;
      const v0=b.v(r,0,0),v1=b.v(0,r,0),v2=b.v(0,0,r);
      b.e(v0,v1,[0,k,0],[k,0,0],{soft:true});
      b.e(v1,v2,[0,0,k],[0,k,0],{soft:true});
      b.e(v2,v0,[k,0,0],[0,0,k],{soft:true});
      return b.build();
    })());
    const pOct=await frameAI.call('scene.create',{type:'spline_patch',name:'Patch_3Sided_SphericalOctant',parent:gPatch,inputs:[spOct]});
    await assign(pOct.hash,matPatch);await place(pOct.hash,patchPos());

    // 5.3 4-sided Twisted Quad (Hyperbolic paraboloid: 4 STRAIGHT edges, NON-PLANAR!)
    const spTwist=await makeSpline('Cage_4Sided_TwistedQuad',(()=>{
      const b=cageBuilder(10);
      const v0=b.v(-55,0,-55),v1=b.v(55,65,-55),v2=b.v(55,0,55),v3=b.v(-55,65,55);
      b.e(v0,v1);b.e(v1,v2);b.e(v2,v3);b.e(v3,v0);
      return b.build();
    })());
    const pTwist=await frameAI.call('scene.create',{type:'spline_patch',name:'Patch_4Sided_TwistedStraightQuad',parent:gPatch,inputs:[spTwist]});
    await assign(pTwist.hash,matPatch);await place(pTwist.hash,patchPos());

    // 5.4 Smooth G1 seam + Hard C0 seam on 3 adjacent curved quads
    const spSeams=await makeSpline('Cage_SmoothAndHardSeams',(()=>{
      const b=cageBuilder(10);
      // 3 patches along X: [-70..-20], [-20..30] (G1 smooth at x=-20), [30..75] (sharp C0 kink at x=30!)
      const v00=b.v(-70,0,-45),v10=b.v(-20,25,-45),v20=b.v(30,25,-45),v30=b.v(68,68,-45);
      const v01=b.v(-70,0,45), v11=b.v(-20,25,45), v21=b.v(30,25,45), v31=b.v(68,68,45);
      // Smooth continuous tangents across v10/v11, sharp 70° bend at v20/v21
      b.e(v00,v10,[16,22,0],[-18,0,0],{soft:true});
      b.e(v10,v20,[18,0,0],[-18,0,0],{soft:true});
      b.e(v20,v30,[10,16,0],[-14,-12,0]);
      b.e(v01,v11,[16,22,0],[-18,0,0],{soft:true});
      b.e(v11,v21,[18,0,0],[-18,0,0],{soft:true});
      b.e(v21,v31,[10,16,0],[-14,-12,0]);
      // Cross ribs with mild Z bulge
      b.e(v00,v01,[0,12,30],[0,12,-30],{soft:true});
      b.e(v10,v11,[0,18,30],[0,18,-30],{soft:true});
      b.e(v20,v21,[0,18,30],[0,18,-30],{soft:true});
      b.e(v30,v31,[0,12,30],[0,12,-30],{soft:true});
      return b.build();
    })());
    const pSeams=await frameAI.call('scene.create',{type:'spline_patch',name:'Patch_SmoothG1_HardC0_Seams',parent:gPatch,inputs:[spSeams]});
    await assign(pSeams.hash,matPatch);await place(pSeams.hash,patchPos());

    // 5.5 5-sided Pentagon Dome
    const spPent=await makeSpline('Cage_5Sided_Pentagon',(()=>{
      const b=cageBuilder(10);
      const r=65,vs=[];
      for(let i=0;i<5;i++){const a=i*2*Math.PI/5;vs.push(b.v(Math.cos(a)*r,10,Math.sin(a)*r));}
      for(let i=0;i<5;i++){
        const a=vs[i],bn=vs[(i+1)%5],pa=b.vertices[a],pb=b.vertices[bn];
        const dx=pb[0]-pa[0],dz=pb[2]-pa[2];
        b.e(a,bn,[dx/3,28,dz/3],[-dx/3,28,-dz/3],{soft:true});
      }
      return b.build();
    })());
    const pPent=await frameAI.call('scene.create',{type:'spline_patch',name:'Patch_5Sided_PentagonDome',parent:gPatch,inputs:[spPent]});
    await assign(pPent.hash,matPatch);await place(pPent.hash,patchPos());

    // 5.6 Mixed topology shell: 3-sided + 4-sided + 5-sided + flat 6-sided cap sharing edges!
    const spMix=await makeSpline('Cage_Mixed_3_4_5_Cap',(()=>{
      const b=cageBuilder(10);
      // Base regular hexagon at y=0 (flat 6-sided cap!)
      const r=55,bot=[],top=[];
      for(let i=0;i<6;i++){const a=i*Math.PI/3;bot.push(b.v(Math.cos(a)*r,0,Math.sin(a)*r));}
      // Top ring: 4 vertices so side faces become mix of quads (sides 0,2,4) & triangles (sides 1,3,5) + top quad!
      const rt=36;
      for(let i=0;i<4;i++){const a=i*Math.PI/2+Math.PI/6;top.push(b.v(Math.cos(a)*rt,62,Math.sin(a)*rt));}
      for(let i=0;i<6;i++){
        const pa=b.vertices[bot[i]],pb=b.vertices[bot[(i+1)%6]];
        b.e(bot[i],bot[(i+1)%6],[(pb[0]-pa[0])/3,0,(pb[2]-pa[2])/3],[(pa[0]-pb[0])/3,0,(pa[2]-pb[2])/3]);
      }
      for(let i=0;i<4;i++){
        const pa=b.vertices[top[i]],pb=b.vertices[top[(i+1)%4]];
        b.e(top[i],top[(i+1)%4],[(pb[0]-pa[0])/3,10,(pb[2]-pa[2])/3],[(pa[0]-pb[0])/3,10,(pa[2]-pb[2])/3],{soft:true});
      }
      // Connect bot[0]->top[0], bot[1]->top[1], bot[2]->top[1], bot[3]->top[2], bot[4]->top[3], bot[5]->top[3]
      // Faces: (bot0,bot1,top1,top0)=4-sided, (bot1,bot2,top1)=3-sided, (bot2,bot3,top2,top1)=4-sided,
      //        (bot3,bot4,top3,top2)=4-sided, (bot4,bot5,top3)=3-sided, (bot5,bot0,top0,top3)=4-sided,
      //        bottom=6-sided flat cap, top=4-sided curved cap!
      const links=[[0,0],[1,1],[2,1],[3,2],[4,3],[5,3]];
      for(const [bi,ti]of links){
        const pa=b.vertices[bot[bi]],pb=b.vertices[top[ti]];
        b.e(bot[bi],top[ti],[(pb[0]-pa[0])*0.15,24,(pb[2]-pa[2])*0.15],[-(pb[0]-pa[0])*0.3,-18,-(pb[2]-pa[2])*0.3],{soft:true});
      }
      return b.build();
    })());
    const pMix=await frameAI.call('scene.create',{type:'spline_patch',name:'Patch_Mixed_3_4_6Cap',parent:gPatch,inputs:[spMix]});
    await assign(pMix.hash,matPatch);await place(pMix.hash,patchPos());

    // 5.7 Flat 6-sided plate WITH circular hole inside spline_patch!
    const spCapHole=await makeSpline('Cage_FlatHexWithHole',(()=>{
      const b=cageBuilder(10);
      const pts=[];
      for(let i=0;i<6;i++){const a=i*Math.PI/3;pts.push([Math.cos(a)*62,0,Math.sin(a)*62]);}
      b.chain(pts,null,true);
      b.circleLoop(0,0,0,24,'xz',true);
      return b.build();
    })());
    const pCapHole=await frameAI.call('scene.create',{type:'spline_patch',name:'Patch_FlatCap_6Sided_Hole',parent:gPatch,inputs:[spCapHole]});
    await assign(pCapHole.hash,matPatch);await place(pCapHole.hash,patchPos());

    // 5.8 Editable Sphere (sphere converted 1 step to editable spline_patch!)
    const sphTmp=await frameAI.call('scene.create',{type:'sphere',name:'Patch_EditableSphere',parent:gPatch,params:{diameter:110,'angle approximation':10}});
    const pEdSph=await frameAI.call('scene.convert',{id:sphTmp.hash});
    await assign(pEdSph.hash,matPatch);await place(pEdSph.hash,patchPos());

    // 5.9 Textured UV 2x2 curved spline_patch (double-click UV tag to inspect in uvedit!)
    const spUV=await makeSpline('Cage_UV_2x2',(()=>{
      const b=cageBuilder(10);
      const g=[];
      for(let r=0;r<=2;r++){
        const row=[];
        for(let c=0;c<=2;c++)row.push(b.v((c-1)*55,Math.cos((r-1)*0.9)*Math.cos((c-1)*0.9)*34,(r-1)*55));
        g.push(row);
      }
      for(let r=0;r<=2;r++)for(let c=0;c<2;c++){
        const pa=b.vertices[g[r][c]],pb=b.vertices[g[r][c+1]];
        b.e(g[r][c],g[r][c+1],[(pb[0]-pa[0])/3,(pb[1]-pa[1])/3+8,0],[(pa[0]-pb[0])/3,(pa[1]-pb[1])/3+8,0],{soft:true});
      }
      for(let r=0;r<2;r++)for(let c=0;c<=2;c++){
        const pa=b.vertices[g[r][c]],pb=b.vertices[g[r+1][c]];
        b.e(g[r][c],g[r+1][c],[0,(pb[1]-pa[1])/3+8,(pb[2]-pa[2])/3],[0,(pa[1]-pb[1])/3+8,(pa[2]-pb[2])/3],{soft:true});
      }
      return b.build();
    })());
    const pUV=await frameAI.call('scene.create',{type:'spline_patch',name:'Patch_UV_Textured_2x2',parent:gPatch,inputs:[spUV]});
    await assign(pUV.hash,matUV);
    await frameAI.call('uv.unwrap',{id:pUV.hash,method:'grid',padding:0.03});
    await place(pUV.hash,patchPos());

    // =========================================================================
    // ROW 5B: BOOLEAN ON SPLINE PRIMITIVES (Sphere - Cylinder watertight check!)
    // =========================================================================
    const gBool=await mkGroup('06_Boolean_Check');
    const bSph=await frameAI.call('scene.create',{type:'sphere',name:'Bool_Sphere',params:{diameter:120,'angle approximation':10}});
    const bCyl=await frameAI.call('scene.create',{type:'cylinder',name:'Bool_Cutter_Cyl',params:{diameter:62,height:160,'angle approximation':10}});
    await place(bCyl.hash,[0,-80,0]);
    const boolObj=await frameAI.call('scene.create',{type:'boolean',name:'Boolean_Sphere_Minus_Cyl',parent:gBool,inputs:[bSph.hash,bCyl.hash],params:{op:'subtract'}});
    await assign(boolObj.hash,matBool);
    await place(boolObj.hash,[760,0,row2Z]);

    // =========================================================================
    // ROW 6 (Z = +1650): MEGA SURFACE WITH 2,500 CURVED 3D PATCHES (50x50)!
    // =========================================================================
    const gMega=await mkGroup('07_MegaSurface_2500');
    const R_GRID=50,C_GRID=50; // 50 x 50 = 2,500 genuinely curved 3D patches!
    const span=1600,stepX=span/C_GRID,stepZ=span/R_GRID;
    const megaHeight=(u,v)=>{
      const dx=u-0.5,dz=v-0.5,rad=Math.hypot(dx,dz);
      const dome=180*Math.exp(-rad*rad*7.5);
      const ripple=48*Math.cos(rad*28)*Math.exp(-rad*rad*1.8);
      const waves=28*Math.sin(u*Math.PI*10)*Math.cos(v*Math.PI*10)+18*Math.sin((u+v)*Math.PI*14);
      return dome+ripple+waves;
    };
    const megaGrad=(u,v)=>{
      const eps=1e-4;
      const dhdu=(megaHeight(u+eps,v)-megaHeight(u-eps,v))/(2*eps*span);
      const dhdv=(megaHeight(u,v+eps)-megaHeight(u,v-eps))/(2*eps*span);
      return [dhdu,dhdv];
    };
    const mVerts={},mSegs={},mSeqs=[];
    const mVid=(r,c)=>'mv_'+r+'_'+c;
    for(let r=0;r<=R_GRID;r++)for(let c=0;c<=C_GRID;c++){
      const u=c/C_GRID,v=r/R_GRID;
      mVerts[mVid(r,c)]=[(u-0.5)*span,megaHeight(u,v),(v-0.5)*span];
    }
    let mNext=1;
    // Horizontal edges (along X) with true smooth C1 + local per-patch arched curvature!
    for(let r=0;r<=R_GRID;r++)for(let c=0;c<C_GRID;c++){
      const a=mVid(r,c),b=mVid(r,c+1),id='ms'+(mNext++),seq='mq'+mNext;
      const u0=c/C_GRID,u1=(c+1)/C_GRID,v=r/R_GRID;
      const [g0x]=megaGrad(u0,v),[g1x]=megaGrad(u1,v);
      const dx=stepX/3,arch=7.5*Math.sin((r+c)*0.8);
      mSegs[id]={id,a,b,ha:[dx,g0x*dx+arch,0],hb:[-dx,-g1x*dx+arch,0],sequence:seq,soft:true};
      mSeqs.push({id:seq,closed:false,first:a,segments:[id]});
    }
    // Vertical edges (along Z) with true smooth C1 + local per-patch arched curvature!
    for(let r=0;r<R_GRID;r++)for(let c=0;c<=C_GRID;c++){
      const a=mVid(r,c),b=mVid(r+1,c),id='ms'+(mNext++),seq='mq'+mNext;
      const u=c/C_GRID,v0=r/R_GRID,v1=(r+1)/R_GRID;
      const [,g0z]=megaGrad(u,v0),[,g1z]=megaGrad(u,v1);
      const dz=stepZ/3,arch=7.5*Math.cos((r-c)*0.8);
      mSegs[id]={id,a,b,ha:[0,g0z*dz+arch,dz],hb:[0,-g1z*dz+arch,-dz],sequence:seq,soft:true};
      mSeqs.push({id:seq,closed:false,first:a,segments:[id]});
    }
    const spMega=await makeSpline('Cage_MegaSurface_50x50',{
      version:2,approximation:{angle:12},next:mNext+2,
      vertices:mVerts,segments:mSegs,sequences:mSeqs,freeHandles:{}
    });
    const tMegaStart=performance.now();
    const megaPatch=await frameAI.call('scene.create',{
      type:'spline_patch',name:'MegaSurface_2500Patches',parent:gMega,inputs:[spMega],
      params:{fsubdivision:0,'auto lod':false}
    });
    const megaBuildMs=performance.now()-tMegaStart;
    await assign(megaPatch.hash,matMega);
    await place(megaPatch.hash,[0,0,1950]);

    // =========================================================================
    // GROUP 8 (X = +1280, Z = +420): NASTY HETEROGENEOUS 10x10 PATCH SURFACE!
    // Mixes straight edges, gentle curves, huge high-curvature arches, S-inflections,
    // single-axis cylindrical bends, bi-axial 3D spatial bends, asymmetric handles,
    // and hard C0 / smooth G1 seams across adjacent patches!
    // =========================================================================
    const gNasty=await mkGroup('08_NastySurface_10x10');
    const NR=10,NC=10,nSpan=600,nStep=nSpan/NC;
    // Deterministic PRNG (Mulberry32) so the nasty torture test is 100% reproducible
    let seed=0x5EED1010;
    const rand=()=>{seed|=0;seed=(seed+0x6D2B79F5)|0;let t=Math.imul(seed^(seed>>>15),1|seed);t=(t+Math.imul(t^(t>>>7),61|t))^t;return ((t^(t>>>14))>>>0)/4294967296;};
    const nVerts={},nSegs={},nSeqs=[];
    const nVid=(r,c)=>'nv_'+r+'_'+c;
    // Assign each cell a curvature regime so neighbors strongly contrast:
    // 0 = flat/straight, 1 = gentle 1-axis X, 2 = strong 1-axis X, 3 = strong 1-axis Z,
    // 4 = strong bi-axial 3D dome, 5 = strong S-wave / saddle, 6 = asymmetric whip!
    const cellMode=Array.from({length:NR},()=>Array.from({length:NC},()=>Math.floor(rand()*7)));
    for(let r=0;r<=NR;r++)for(let c=0;c<=NC;c++){
      const x=(c-NC/2)*nStep,z=(r-NR/2)*nStep;
      // Vary vertex heights non-uniformly so some patches are flat plateaus and others are twisted ramps
      const m=cellMode[Math.min(r,NR-1)][Math.min(c,NC-1)];
      let y=0;
      if(m===0)y=0;
      else if(m===1)y=12*Math.sin(c*0.9);
      else if(m===2)y=32*Math.sin(c*1.4);
      else if(m===3)y=32*Math.cos(r*1.4);
      else if(m===4)y=48*Math.sin(r*1.2)*Math.cos(c*1.1);
      else if(m===5)y=(rand()-0.5)*75;
      else y=(rand()-0.5)*50;
      // Small bounded XZ jitter on interior vertices for skewed non-rectangular quads
      const jx=(c>0&&c<NC&&m>=4)?(rand()-0.5)*14:0;
      const jz=(r>0&&r<NR&&m>=4)?(rand()-0.5)*14:0;
      nVerts[nVid(r,c)]=[x+jx,y,z+jz];
    }
    let nNext=1;
    function makeNastyEdge(a,b,axis,r,c){
      const pa=nVerts[a],pb=nVerts[b];
      const dx=pb[0]-pa[0],dy=pb[1]-pa[1],dz=pb[2]-pa[2];
      // Pick regime from incident cells
      const mA=cellMode[Math.min(r,NR-1)][Math.min(c,NC-1)];
      const mB=axis==='x'?cellMode[Math.max(0,r-1)][Math.min(c,NC-1)]:cellMode[Math.min(r,NR-1)][Math.max(0,c-1)];
      const mode=(rand()<0.55)?mA:mB;
      let ha=[0,0,0],hb=[0,0,0],soft=false;
      if(mode===0){
        // Completely straight edge (outer=1!)
        ha=[0,0,0];hb=[0,0,0];
      }else if(mode===1){
        // Single-axis gentle bend ONLY along X (Z edges stay straight -> anisotropic quad!)
        if(axis==='x'){ha=[dx*0.33,dy*0.33+10,dz*0.33];hb=[-dx*0.33,-dy*0.33+10,-dz*0.33];soft=true;}
      }else if(mode===2){
        // Huge single-axis bend along X, straight along Z (high anisotropy!)
        if(axis==='x'){const sgn=rand()<0.5?1:-1;ha=[dx*0.28,dy*0.2+sgn*46,dz*0.28];hb=[-dx*0.28,-dy*0.2+sgn*46,-dz*0.28];soft=true;}
      }else if(mode===3){
        // Huge single-axis bend along Z, straight along X!
        if(axis==='z'){const sgn=rand()<0.5?1:-1;ha=[dx*0.28,dy*0.2+sgn*46,dz*0.28];hb=[-dx*0.28,-dy*0.2+sgn*46,-dz*0.28];soft=true;}
      }else if(mode===4){
        // Strong bi-axial 3D arch (both Y bulge + sideways lateral swing!)
        const sY=rand()<0.5?1:-1,sLat=(rand()-0.5)*22;
        if(axis==='x'){ha=[dx*0.3,dy*0.25+sY*40,sLat];hb=[-dx*0.3,-dy*0.25+sY*40,-sLat];}
        else{ha=[sLat,dy*0.25+sY*40,dz*0.3];hb=[-sLat,-dy*0.25+sY*40,-dz*0.3];}
        soft=true;
      }else if(mode===5){
        // Strong S-inflection curve (opposite-sign vertical handles -> totalTurn >> endAngle!)
        const amp=34+rand()*20,sgn=rand()<0.5?1:-1;
        ha=[dx*0.35,dy*0.2+sgn*amp,dz*0.35];
        hb=[-dx*0.35,-dy*0.2-sgn*amp,-dz*0.35];
        soft=true;
      }else{
        // Highly asymmetric handles (tiny ha, huge curved hb -> tests arcMap parameterization!)
        const sgn=rand()<0.5?1:-1;
        ha=[dx*0.08,dy*0.08+sgn*4,dz*0.08];
        hb=[-dx*0.62,-dy*0.35+sgn*42,-dz*0.62];
        soft=rand()<0.5;
      }
      const id='ns'+(nNext++),seq='nq'+nNext;
      nSegs[id]={id,a,b,ha,hb,sequence:seq,soft};
      nSeqs.push({id:seq,closed:false,first:a,segments:[id]});
    }
    for(let r=0;r<=NR;r++)for(let c=0;c<NC;c++)makeNastyEdge(nVid(r,c),nVid(r,c+1),'x',r,c);
    for(let r=0;r<NR;r++)for(let c=0;c<=NC;c++)makeNastyEdge(nVid(r,c),nVid(r+1,c),'z',r,c);
    const spNasty=await makeSpline('Cage_Nasty_10x10',{
      version:2,approximation:{angle:10},next:nNext+2,
      vertices:nVerts,segments:nSegs,sequences:nSeqs,freeHandles:{}
    });
    const nastyPatch=await frameAI.call('scene.create',{
      type:'spline_patch',name:'NastySurface_10x10_MixedCurvature',parent:gNasty,inputs:[spNasty],
      params:{fsubdivision:0,'auto lod':false}
    });
    await assign(nastyPatch.hash,matNasty);
    await place(nastyPatch.hash,[-1250,20,1550]);

    // Clear selection & frame the entire zoo + mega surface cleanly via native focusSelection + pull back 1.45x
    await frameAI.call('scene.select',{ids:[]});
    await frameAI.call('view.set',{index:0,single:true,mode:'object',shading:'solid-isoparms',focusSelection:true});
    const cam0=Array.from(frameEngine.viewState);
    const wideCam=cam0.slice();
    for(let k=0;k<3;k++)wideCam[8+k]=cam0[5+k]+(cam0[8+k]-cam0[5+k])*1.45;
    wideCam[11]=cam0[11]*1.45;
    await frameAI.call('view.set',{index:0,camera:wideCam});

    const inspectBefore=await frameAI.call('scene.inspect');
    const buildErrors=inspectBefore.objects.filter(o=>o.buildError).map(o=>({name:o.name,type:o.type,error:o.buildError}));
    if(buildErrors.length)return {buildErrors,reloadErrors:[],objectCount:inspectBefore.objects.length,summaryRows:inspectBefore.objects.filter(o=>o.mesh&&o.mesh.triangles>0).map(o=>({name:o.name,type:o.type,tris:o.mesh.triangles}))};
    const exported=await frameAI.call('scene.export',{includeData:true});
    const totalBuildMs=performance.now()-tBuildStart;

    // Now test reopening the saved HASH from scratch to measure cold load time on the current engine!
    const tOpenStart=performance.now();
    await frameAI.call('scene.open',{name:'spline-surface-zoo.hash',base64:exported.base64});
    const coldOpenMs=performance.now()-tOpenStart;
    const inspectAfter=await frameAI.call('scene.inspect');
    const reloadErrors=inspectAfter.objects.filter(o=>o.buildError).map(o=>({name:o.name,type:o.type,error:o.buildError}));

    const summaryRows=inspectAfter.objects
      .filter(o=>o.mesh&&o.mesh.triangles>0)
      .map(o=>({name:o.name,type:o.type,tris:o.mesh.triangles,verts:o.mesh.vertices,cells:o.spline?.cells??null}));

    return {
      base64:exported.base64,
      bytes:exported.bytes,
      totalBuildMs,
      megaBuildMs,
      coldOpenMs,
      objectCount:inspectAfter.objects.length,
      meshCount:inspectAfter.stats.meshes,
      totalVertices:inspectAfter.stats.vertices,
      totalTriangles:inspectAfter.stats.triangles,
      buildErrors,
      reloadErrors,
      summaryRows
    };
  });

  const gpu=await page.evaluate(async()=>({
    validation:(await frameEngine.renderer.device.popErrorScope())?.message||null,
    uncaptured:window.__gpuErrors
  }));

  if(result.buildErrors.length||result.reloadErrors.length||pageErrors.length||gpu.validation||gpu.uncaptured.length){
    console.error('ERRORS:',JSON.stringify({buildErrors:result.buildErrors,reloadErrors:result.reloadErrors,pageErrors,gpu},null,2));
    process.exitCode=1;
  }else{
    const buf=Buffer.from(result.base64,'base64');
    await writeFile(outPath,buf);
    if(process.env.ZOO_SCREENSHOT){
      await page.evaluate(()=>frameEngine.draw(true));
      await page.waitForTimeout(200);
      await page.screenshot({path:process.env.ZOO_SCREENSHOT});
    }
    console.log('SAVED:',outPath.pathname);
    console.log(JSON.stringify({
      bytes:buf.byteLength,
      totalBuildMs:Math.round(result.totalBuildMs),
      megaBuildMs:Math.round(result.megaBuildMs),
      coldOpenMs:Math.round(result.coldOpenMs),
      objectCount:result.objectCount,
      meshCount:result.meshCount,
      totalVertices:result.totalVertices,
      totalTriangles:result.totalTriangles,
      objects:result.summaryRows,
      gpu
    },null,2));
  }
}finally{
  await session.close();
}

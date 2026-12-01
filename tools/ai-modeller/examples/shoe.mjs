/** Sparse native spline model of the user's low-heel Mary Jane reference. */
import {createBuckle} from './shoe-buckle.mjs';
const add=(a,b)=>a.map((v,i)=>v+b[i]),sub=(a,b)=>a.map((v,i)=>v-b[i]),mul=(a,s)=>a.map(v=>v*s);
const len=a=>Math.hypot(...a),unit=a=>mul(a,1/(len(a)||1)),mix=(a,b,t)=>add(mul(a,1-t),mul(b,t));
const cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]];
const upperMaterial={name:'Lilac patent upper',color:[.85,.69,.79],roughness:.23,metallic:0};
const soleMaterial={name:'Lilac sole edge',color:[.73,.61,.70],roughness:.36,metallic:0};
const tipMaterial={name:'Dark heel rubber',color:[.15,.115,.135],roughness:.72,metallic:0};
const KAPPA=4*(Math.sqrt(2)-1)/3;
function span(K,cage,a,b,ha=[0,0,0],hb=[0,0,0],{soft=true,border=false}={}){
 const id=K.addSplineSegment(cage,K.addSplineSequence(cage),a,b,ha,hb);cage.segments[id].soft=soft;if(border)cage.segments[id].boundary=true;return id;
}
function ring(K,cage,points,{border=false,directions,handles}={}){
 const seq=K.addSplineSequence(cage,true),ids=points.map(p=>K.addSplineVertex(cage,p)),n=points.length;
 const tangents=points.map((p,i)=>directions?unit(directions[i]):unit(add(unit(sub(p,points[(i+n-1)%n])),unit(sub(points[(i+1)%n],p)))));
 const edges=ids.map((id,i)=>{const j=(i+1)%n,chord=len(sub(points[j],points[i]));
  const h=handles?.[i]||[mul(tangents[i],chord*.34),mul(tangents[j],-chord*.34)];
  const e=K.addSplineSegment(cage,seq,id,ids[j],h[0],h[1]);cage.segments[e].soft=true;if(border)cage.segments[e].boundary=true;return e;});
 return {ids,edges,points};
}
function split(points,t=.5){
 const a=mix(points[0],points[1],t),b=mix(points[1],points[2],t),c=mix(points[2],points[3],t),d=mix(a,b,t),e=mix(b,c,t),m=mix(d,e,t);
 return {left:[points[0],a,d,m],right:[m,e,c,points[3]],mid:m};
}
function segmentFromCubic(K,cage,a,b,p){return span(K,cage,a,b,sub(p[1],p[0]),sub(p[2],p[3]));}
function component(id,name,material,cage,landmarks={}){return {id,name,material:structuredClone(material),cage,landmarks};}
// Eight useful controls: four straight sides joined by four true cubic corners.
function roundedRectangle(hw,front,back,r,y){
 const p=[[hw-r,front],[hw,front-r],[hw,back+r],[hw-r,back],[-hw+r,back],[-hw,back+r],[-hw,front-r],[-hw+r,front]];
 const points=p.map(([x,z])=>[x,typeof y==='function'?y(z):y,z]);
 const ends=[[1,0],[0,-1],[0,-1],[-1,0],[-1,0],[0,1],[0,1],[1,0]];
 const handles=p.map((_,i)=>{const j=(i+1)%8;if(i%2)return [mul(sub(points[j],points[i]),1/3),mul(sub(points[i],points[j]),1/3)];
  const vector=([x,z])=>{const deltaZ=z*r*KAPPA;return [x*r*KAPPA,typeof y==='function'?y(p[i][1]+deltaZ)-y(p[i][1]):0,deltaZ];};
  const next=ends[j],start=vector(ends[i]);const dz=-next[1]*r*KAPPA;
  return [start,[-next[0]*r*KAPPA,typeof y==='function'?y(p[j][1]+dz)-y(p[j][1]):0,dz]];});
 return {points,handles};
}
export async function createShoe(K,{length=260,width=92,height=123,approximation=6,upperApproximation=Math.min(approximation,2),buckle=true}={}){
 for(const [name,value]of Object.entries({length,width,height,approximation,upperApproximation}))if(!Number.isFinite(value)||value<=0)throw Error('Invalid shoe '+name);
 if([approximation,upperApproximation].some(a=>a<1||a>180))throw Error('Invalid approximation');
 const scale=[width/92,height/123,length/260],v=p=>p.map((x,i)=>x*scale[i]),pts=a=>a.map(v),fresh=()=>K.createSplineData({angle:approximation});
 const base=pts([[0,13,130],[31,11,121],[46,8,82],[41,9,24],[29,32,-45],[31,46,-101],[0,48,-130],[-31,46,-101],[-28,32,-45],[-38,9,24],[-43,8,82],[-29,11,121]]);
 const baseDirections=[[1,0,0],[.8,0,-.8],[0,0,-1],[-.12,.04,-1],[-.1,.43,-1],[-.65,.16,-1],[-1,0,0],[-.65,-.16,1],[-.1,-.43,1],[.12,-.04,1],[0,0,1],[.8,0,.8]].map(v);
 const mouth=pts([[0,51,72],[25,49,64],[35,44,40],[33,52,-7],[27,82,-57],[23,115,-107],[0,122,-112],[-23,115,-107],[-26,81,-57],[-31,51,-7],[-33,44,40],[-24,49,64]]);
 const starts=pts([[0,29,0],[3,27,1],[4,24,0],[1,19,0],[3,20,-2],[2,27,-5],[0,26,-14],[-2,27,-5],[-3,20,-2],[-1,19,0],[-4,24,0],[-3,27,1]]);
 const ends=pts([[0,0,24],[7,0,22],[7,-2,16],[4,-12,7],[1,-19,3],[3,-24,-5],[0,-15,-12],[-3,-24,-5],[-1,-19,3],[-4,-12,7],[-7,-2,16],[-7,0,22]]);
 // One master cubic per station. An extra shoulder ring over-constrains the
 // native ribbon interior; omit it and keep the original full cubic handles.
 const upper=K.createSplineData({angle:upperApproximation}),lower=ring(K,upper,base,{border:true,directions:baseDirections});
 const opening=ring(K,upper,mouth);
 for(let i=0;i<12;i++)span(K,upper,lower.ids[i],opening.ids[i],starts[i],ends[i]);
 // Small rolled mouth edge belongs to the exterior; no lining or insole skin.
 const lipPoints=mouth.map((p,i)=>{const tangent=sub(mouth[(i+1)%12],mouth[(i+11)%12]);const outward=unit([-tangent[2],0,tangent[0]]);return sub(p,add(mul(outward,1.35*scale[0]),v([0,.4,0])));});
 const lip=ring(K,upper,lipPoints,{border:true});
 for(let i=0;i<12;i++)span(K,upper,opening.ids[i],lip.ids[i],mul(unit(mul(ends[i],-1)),.7*scale[1]),v([0,.55,0]));

 const sole=fresh(),soleTop=ring(K,sole,base,{border:true,directions:baseDirections});
 const soleBottomPoints=base.map((p,i)=>[p[0]*.99,p[1]-(i<=3||i>=9?7:i===4||i===8?4:2)*scale[1],p[2]]);
 const soleBottom=ring(K,sole,soleBottomPoints,{directions:baseDirections});
 for(let i=0;i<12;i++){
  const outward=unit([base[i][0],0,base[i][2]+15*scale[2]]),thick=base[i][1]-soleBottomPoints[i][1];
  span(K,sole,soleTop.ids[i],soleBottom.ids[i],add(mul(outward,.7*scale[0]),[0,-thick*.3,0]),add(mul(outward,.5*scale[0]),[0,thick*.3,0]),{soft:false});
 }
 for(let i=1;i<6;i++)span(K,sole,soleBottom.ids[i],soleBottom.ids[12-i]);
 for(const [i,j]of [[1,10],[4,7]])span(K,sole,soleBottom.ids[i],soleBottom.ids[j]);

 const heel=fresh();
 const heelHigh=roundedRectangle(29,-68,-128,20,z=>42.6+(-z-73)*.077);
 // A common parameterized footprint keeps adjacent ruled heel faces tangent.
 // The lower footprint is a slightly wider fore/aft flare of the same profile.
 const heelLow={points:heelHigh.points.map(p=>[p[0]*27/29,4.5,(p[2]+98)*65/60-95.5]),
  handles:heelHigh.handles.map(h=>h.map(p=>[p[0]*27/29,0,p[2]*65/60]))};
 const makeRect=(cage,rectangle,border)=>ring(K,cage,pts(rectangle.points),{border,handles:rectangle.handles.map(h=>h.map(v))});
 const heelBottom=makeRect(heel,heelLow,true),heelTop=makeRect(heel,heelHigh,true);
 for(let i=0;i<8;i++){
  const delta=v(mul(sub(heelHigh.points[i],heelLow.points[i]),1/3));
  span(K,heel,heelBottom.ids[i],heelTop.ids[i],delta,mul(delta,-1));
 }
 const tip=fresh(),tipBottom=makeRect(tip,{...heelLow,points:heelLow.points.map(p=>[p[0],0,p[2]])},false),tipTop=makeRect(tip,heelLow,true);
 for(let i=0;i<8;i++)span(K,tip,tipBottom.ids[i],tipTop.ids[i],v([0,1.5,0]),v([0,-1.5,0]),{soft:false});

 const strap=fresh();
 const strapCenters=[[-29.5,68,-35],null,[0,108,5],null,[30.8,84,-32],[28.95,66,-52]];
 const strapWidths=[[.11,.93,-.35],null,[0,.60,-.80],null,[-.11,.93,-.35],[-.11,.93,-.35]].map(w=>w&&unit(w));
 const buckleDirection=unit([1,-9,-18]);
 const leftMaster=[strapCenters[0],[-35,106,0],[-16,108,5],strapCenters[2]];
 const rightMaster=[strapCenters[2],[17,108,5],sub(strapCenters[4],mul(buckleDirection,14)),strapCenters[4]];
 const tailMaster=[strapCenters[4],add(strapCenters[4],mul(buckleDirection,8)),[28.45,70,-44],strapCenters[5]];
 strapCenters[1]=split(leftMaster).mid;strapCenters[3]=split(rightMaster).mid;
 strapWidths[1]=mix(strapWidths[0],strapWidths[2],.5);strapWidths[3]=mix(strapWidths[2],strapWidths[4],.5);
 const rowCurves=[1,-1].map(side=>{
  // Ease the width director with zero derivative at the master endpoints:
  // the two edge rails then share the crown/buckle tangent without a kink.
  const offset=(curve,a,b)=>curve.map((p,i)=>v(add(p,mul(strapWidths[i<2?a:b],side*7.5))));
  const l=split(offset(leftMaster,0,2)),r=split(offset(rightMaster,2,4));
  return [l.left,l.right,r.left,r.right,offset(tailMaster,4,5)];
 });
 const ids=rowCurves.map(curves=>[curves[0][0],...curves.map(c=>c[3])].map(p=>K.addSplineVertex(strap,p)));
 for(let row=0;row<2;row++)for(let i=0;i<5;i++)segmentFromCubic(K,strap,ids[row][i],ids[row][i+1],rowCurves[row][i]);
 for(let i=0;i<6;i++){
  const h=i===5?v(mul(unit([.5,-4,-8]),8)):v([0,0,0]);span(K,strap,ids[0][i],ids[1][i],h,h);
 }
 const components=[component('upper','Upper — rounded exterior',upperMaterial,upper,{soleRim:lower.ids,opening:opening.ids,lip:lip.ids}),
  component('sole','Thin sole — exterior and underside',soleMaterial,sole,{upperRim:soleTop.ids,lowerRim:soleBottom.ids}),
  component('heel','Low block heel',upperMaterial,heel,{bottom:heelBottom.ids,top:heelTop.ids}),component('heel-tip','Heel rubber',tipMaterial,tip),
  component('strap','Forward-arched instep strap',upperMaterial,strap,{rear:ids[0],front:ids[1]})];
 if(buckle){
  const u=buckleDirection,w=strapWidths[4],n=unit(cross(u,w));
  const hardware=createBuckle(K,{center:add(strapCenters[4],mul(n,1.2)),u,v:w,width:29.5,height:27.5,tubeRadius:1.15,bulge:.43,approximation});
  for(const part of hardware){for(const [id,p]of Object.entries(part.cage.vertices))part.cage.vertices[id]=v(p);for(const edge of Object.values(part.cage.segments)){edge.ha=v(edge.ha);edge.hb=v(edge.hb);}}
  components.push(...hardware);
 }
 return {schema:'frame-ai-cage/1',name:'Mary Jane — low heel and heart buckle',units:'mm',components,references:[],metadata:{
  axes:{x:'width, positive outside',y:'up',z:'forward toward toe'},dimensionsAreAssumed:true,
  referenceBasis:'Latest user collage: low broad heel, rounded blunt toe, pale lilac patent leather and silver heart buckle.',
  scope:'Exterior and rolled edge only; no lining, insole, stitches or tread.',
  expectedOpenings:['upper: mouth and sole rim','sole: upper rim','heel: terminal rims','heel-tip: top rim','strap: perimeter'],
  authoring:{length,width,height,approximation,upperApproximation},upperRails:'One full master cubic per station; base, opening and small exterior lip, without an intermediate shoulder ring.'}};
}

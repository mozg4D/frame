// A deliberately complex editable engineering workload, arranged as a stylized
// mining excavator assembly. This is a profiling fixture, not dimensioned CAD.
import {createHash} from 'node:crypto';
import {isMainModule} from '../test-policy.mjs';
import {ensureZoo, rgbaPNG, zooCLI} from './zoo-fixture.mjs';

const id=(kind,n)=>createHash('sha256').update('frame-engineering-zoo-v3:'+kind+':'+n).digest('hex').slice(0,32);
const I=()=>[1,0,0,0,1,0,0,0,1,0,0,0];
function frame(position=[0,0,0],rotation=[0,0,0]){const [x,y,z]=rotation.map(v=>v*Math.PI/180),cx=Math.cos(x),sx=Math.sin(x),cy=Math.cos(y),sy=Math.sin(y),cz=Math.cos(z),sz=Math.sin(z);return [cz*cy,sz*cy,-sy,cz*sy*sx-sz*cx,sz*sy*sx+cz*cx,cy*sx,cz*sy*cx+sz*sx,sz*sy*cx-cz*sx,cy*cx,...position];}
const point=(matrix,p)=>[0,1,2].map(k=>matrix[k]*p[0]+matrix[3+k]*p[1]+matrix[6+k]*p[2]+matrix[9+k]);
function png(index, size = 512) {
 return rgbaPNG(size, (raw, at, x, y) => {
  const grain=((x*13+y*17+index*29)^((x>>3)*37+(y>>2)*11))&31,seam=x%128<3||y%128<3,streak=Math.sin(x*.11+Math.sin(y*.019)*2)*6;
  if(index>=48){raw[at]=128+Math.round(Math.sin(x*.071+index)*13+streak);raw[at+1]=128+Math.round(Math.cos(y*.083+index)*10);raw[at+2]=250;}
  else if(index>=32){const value=130+grain+(seam?-55:0)+Math.round(streak);raw[at]=raw[at+1]=raw[at+2]=value;}
  else{const steel=index%4===0,base=steel?[160,172,184]:[225,178,62];for(let k=0;k<3;k++)raw[at+k]=Math.max(0,Math.min(255,base[k]+grain-15+(seam?-35:0)+Math.round(streak)));if(index%7===0&&((x+y+index*11)%180)<16){raw[at]=45;raw[at+1]=45;raw[at+2]=42;}}
  raw[at+3]=255;
 });
}
function cage(angle=14){return {version:2,approximation:{angle},next:100000,vertices:{},segments:{},sequences:[],freeHandles:{}};}
function edge(data,a,b,ha=[0,0,0],hb=[0,0,0],sequence=null){const n=Object.keys(data.segments).length,s='s'+n,q=sequence||{id:'q'+data.sequences.length,closed:false,first:a,segments:[]};if(!sequence)data.sequences.push(q);data.segments[s]={id:s,a,b,ha,hb,soft:ha.some(Boolean)||hb.some(Boolean),sequence:q.id};q.segments.push(s);return s;}
function transformed(data,matrix){const d=structuredClone(data);for(const p of Object.values(d.vertices))p.splice(0,3,...point(matrix,p));for(const e of Object.values(d.segments))for(const key of ['ha','hb']){const p=e[key];e[key]=[0,1,2].map(k=>matrix[k]*p[0]+matrix[3+k]*p[1]+matrix[6+k]*p[2]);}return d;}

// Every panel has its own dimensions, curvature, twist and graph. Cubic edge
// controls follow the surface derivatives rather than a shared stock primitive.
export function panelCage(seed,{columns=3+seed%5,rows=2+(seed>>2)%4,width=180+seed%19*11,height=110+seed%23*7,rise=8+seed%17,twist=(seed%13-6)*2}={}){
 const d=cage(14),phase=(seed%29)*.071,at=(u,v)=>[width*u,height*v,rise*Math.sin(Math.PI*u)*Math.sin(Math.PI*v)+twist*(u-.5)*(v-.5)+Math.sin(u*5.1+phase)*Math.sin(v*3.7+phase)*rise*.18],derivative=(u,v,axis)=>{const h=1e-5,a=at(u-(axis===0?h:0),v-(axis===1?h:0)),b=at(u+(axis===0?h:0),v+(axis===1?h:0));return b.map((x,k)=>(x-a[k])/(2*h));};
 for(let y=0;y<=rows;y++)for(let x=0;x<=columns;x++)d.vertices['v'+(y*(columns+1)+x)]=at(x/columns,y/rows);
 for(let y=0;y<=rows;y++)for(let x=0;x<columns;x++){const a=y*(columns+1)+x,b=a+1;edge(d,'v'+a,'v'+b,derivative(x/columns,y/rows,0).map(v=>v/(3*columns)),derivative((x+1)/columns,y/rows,0).map(v=>-v/(3*columns)));}
 for(let y=0;y<rows;y++)for(let x=0;x<=columns;x++){const a=y*(columns+1)+x,b=a+columns+1;edge(d,'v'+a,'v'+b,derivative(x/columns,y/rows,1).map(v=>v/(3*rows)),derivative(x/columns,(y+1)/rows,1).map(v=>-v/(3*rows)));}
 // Some sheets are triangulated cages, others use only four-sided patches.
 if(seed%4===0)for(let y=0;y<rows;y+=2){const a=y*(columns+1)+(seed%columns),b=a+columns+2;edge(d,'v'+a,'v'+b);}
 return d;
}
export function beamCage(seed,{stations=4+seed%5,length=350+seed%29*31,width=55+seed%17*5,height=75+seed%13*7,rise=20+seed%19*5}={}){
 const d=cage(16),center=t=>[Math.sin(t*Math.PI)*width*.2,rise*Math.sin(t*Math.PI*.72),length*t];
 for(let j=0;j<stations;j++){const t=j/(stations-1),c=center(t),taper=1-t*(.08+(seed%7)*.025);for(let k=0;k<4;k++)d.vertices['v'+(j*4+k)]=[c[0]+(k===0||k===3?-1:1)*width*taper/2,c[1]+(k<2?-1:1)*height*taper/2,c[2]];for(let k=0;k<4;k++)edge(d,'v'+(j*4+k),'v'+(j*4+(k+1)%4));}
 for(let j=0;j<stations-1;j++)for(let k=0;k<4;k++){const a='v'+(j*4+k),b='v'+((j+1)*4+k),delta=d.vertices[b].map((v,i)=>(v-d.vertices[a][i])/3);delta[1]+=Math.cos((j+.5)/(stations-1)*Math.PI)*rise*.07;edge(d,a,b,delta,delta.map(v=>-v));}
 return d;
}
function profile(seed,radius=16,{segments=4+seed%3,inner=0,oval=1}={}){
 const d=cage(16);for(const [ring,r]of (inner?[[0,radius],[1,radius*inner]]:[[0,radius]])){const q={id:'q'+ring,closed:true,first:'v'+ring+'_0',segments:[]};d.sequences.push(q);const h=4/3*Math.tan(Math.PI/(2*segments));for(let i=0;i<segments;i++){const a=i*Math.PI*2/segments;d.vertices['v'+ring+'_'+i]=[r*Math.cos(a),r*oval*Math.sin(a),0];}for(let i=0;i<segments;i++){const a=i*Math.PI*2/segments,b=(i+1)*Math.PI*2/segments;edge(d,'v'+ring+'_'+i,'v'+ring+'_'+((i+1)%segments),[-Math.sin(a)*r*h,Math.cos(a)*r*oval*h,0],[Math.sin(b)*r*h,-Math.cos(b)*r*oval*h,0],q);}}
 return d;
}
function route(seed,length=500,radius=100){const d=cage(16),segments=4+seed%7,q={id:'q0',closed:false,first:'v0',segments:[]};d.sequences.push(q);const at=t=>[Math.sin(t*Math.PI*(1+(seed%3)*.3)+seed*.13)*radius*(.3+t),Math.sin(t*Math.PI*.7+seed*.071)*radius*.65,length*t],tangent=t=>[Math.cos(t*Math.PI*(1+(seed%3)*.3)+seed*.13)*Math.PI*(1+(seed%3)*.3)*radius*(.3+t)+Math.sin(t*Math.PI*(1+(seed%3)*.3)+seed*.13)*radius,Math.cos(t*Math.PI*.7+seed*.071)*Math.PI*.7*radius*.65,length];for(let j=0;j<=segments;j++)d.vertices['v'+j]=at(j/segments);for(let j=0;j<segments;j++)edge(d,'v'+j,'v'+(j+1),tangent(j/segments).map(v=>v/(segments*3)),tangent((j+1)/segments).map(v=>-v/(segments*3)),q);return d;}
function flangeProfile(seed){const d=cage(17),count=8+seed%5,q={id:'q0',closed:true,first:'v0',segments:[]};d.sequences.push(q);for(let i=0;i<count;i++){const a=i*Math.PI*2/count,r=45+seed%19+(i%2)*7;d.vertices['v'+i]=[r*Math.cos(a),r*(.7+(seed%7)*.05)*Math.sin(a),0];}for(let i=0;i<count;i++)edge(d,'v'+i,'v'+((i+1)%count),[0,0,0],[0,0,0],q);const hole=profile(seed+1,8+seed%7,{segments:4});for(const [v,p]of Object.entries(hole.vertices))d.vertices['hole_'+v]=p;for(const sequence of hole.sequences){const q={...sequence,id:'hole_'+sequence.id,first:'hole_'+sequence.first,segments:[]};d.sequences.push(q);for(const sid of sequence.segments){const e=hole.segments[sid],id=edge(d,'hole_'+e.a,'hole_'+e.b,e.ha,e.hb,q);d.segments[id].boundary=true;}}return d;}
function latheProfile(seed){const d=cage(16),r=18+seed%23,h=24+seed%31,points=[[r,0,0],[r+8+seed%4,0,0],[r+10,h*.17,0],[r+7,h*.72,0],[r+12,h,0],[r,h,0],[r-3,h*.8,0],[r-3,h*.2,0]],q={id:'q0',closed:true,first:'v0',segments:[]};d.sequences.push(q);points.forEach((p,i)=>d.vertices['v'+i]=p);points.forEach((p,i)=>edge(d,'v'+i,'v'+((i+1)%points.length),[0,0,0],[0,0,0],q));return d;}

export function buildEngineeringScene({count=10000,K}={}){
 if(!K)throw Error('Owning spline kernel is required');if(!Number.isInteger(count)||count<1000)throw Error('Engineering fixture count must be at least1000');
 const objects=[],tags=[],handles={},scale=count/10000,number=n=>Math.max(1,Math.floor(n*scale)),materialCount=128,textureCount=64,materials=Array.from({length:materialCount},(_,i)=>{const family=i>>5,h=family===0?42+i%9-4:family===1?205:family===2?i%2?7:0:215+(i%8)*5,s=family===0?75:family===1?12:family===2?i%2?85:3:65,l=family===0?43+i%14:family===1?28+i%25:family===2?i%2?45:12:42+i%18;return {uid:id('material',i),name:'Engineering '+['coating','steel','rubber / warning','detail'][family]+' '+i,values:Float64Array.from([h,s,l,0,30+i%45,family===1?75:10,0,family===2?25:12,4,0,0,0,0,50,100,0,1]),maps:[id('texture',i%32),null,null,null,id('texture',32+i%16),null,id('texture',48+i%16),null]};}),textures=Array.from({length:textureCount},(_,i)=>({uid:id('texture',i),bytes:png(i)}));
 const add=(type,name,parent,params={},position=[0,0,0],rotation=[0,0,0],data)=>{const n={hash:id('object',objects.length),type,name,parent:parent?.hash||parent||null,params,matrix:frame(position,rotation),tags:[],...data?{data,pivot:I()}:{} };objects.push(n);return n;},tag=(owner,index,mask)=>{const t={uid:id('tag',tags.length),material:materials[(index%materialCount+materialCount)%materialCount].uid,...mask?{mask}:{}};tags.push(t);owner.tags.push(t);return t;};
 const root=add('group','Engineering workload — stylized mining excavator',null);handles.root=root.hash;
 const chassis=add('group','Undercarriage and track frames',root,{},[0,0,0]),house=add('group','Rotating house and service enclosures',root,{},[0,1350,0]),boom=add('group','Boom fabrication',root,{},[0,2000,700],[0,0,0]),stick=add('group','Stick fabrication',root,{},[0,3700,3600],[0,0,0]),bucket=add('group','Bucket and linkage',root,{},[0,1900,5700]),hydraulics=add('group','Hydraulic pipework and hose routing',root),electrical=add('group','Electrical harnesses and junction hardware',house),reference=add('group','Shared standard hardware sources',root);reference.visible=false;
 handles.group=boom.hash;const tracks=[-1,1].map(side=>add('group',side<0?'Left crawler assembly':'Right crawler assembly',chassis,{},[side*1450,480,0]));
 const sections=[chassis,house,boom,stick,bucket,hydraulics,electrical],slots=[];for(let i=0;i<number(56);i++){const parent=sections[i%sections.length],name=['Bearing seat','Service hatch','Rib pack','Valve bank','Cable tray','Access panel','Clevis reinforcement'][i%7]+' assembly '+i,position=parent===boom?[i%3*130-130,Math.floor(i/3)%5*160,(i*271)%2300]:parent===stick?[i%3*110-110,Math.floor(i/3)%4*140,(i*157)%1800]:parent===bucket?[(i%6-2.5)*240,(i*83)%450,(i*127)%700]:parent===house?[(i%5-2)*340,300+(i*137)%1400,(i*293)%2200-1100]:[(i%7-3)*250,250+(i*97)%1000,(i*311)%3500-1750];slots.push(add('group',name,parent,{},position,[0,(i%4)*90,0]));}handles.deepGroup=slots.at(-1).hash;
 const sourcePool=[],assemblyPool=[],summary={dense:[],cages:0,vertices:0,segments:0,cells:0,estimatedSourceTriangles:0,graphs:new Set(),geometry:new Set()};let surfaceSeed=0;
 const note=data=>{const validation=K.validateSpline(data);if(!validation.ok)throw Error(validation.errors.join(';'));summary.cages++;summary.vertices+=Object.keys(data.vertices).length;summary.segments+=Object.keys(data.segments).length;summary.graphs.add([Object.keys(data.vertices).length,Object.keys(data.segments).length,data.sequences.map(q=>q.segments.length).sort((a,b)=>a-b).join(',')].join('|'));summary.geometry.add(createHash('sha256').update(JSON.stringify(data)).digest('hex'));};
 const source=(owner,data,name,position=[0,0,0],rotation=[0,0,0])=>{note(data);return add('spline',name,owner,{'angle approximation':data.approximation.angle},position,rotation,data);};
 const patch=(parent,name,data,position=[0,0,0],rotation=[0,0,0],material=surfaceSeed++)=>{const n=add('spline_patch',name,parent,{},position,rotation),child=source(n,data,name+' control network');tag(n,material);sourcePool.push(n);if(parent!==reference){handles.patch??=n.hash;handles.childSpline??=child.hash;}return {owner:n,child};};
 const cellMasks=(owner,children,materialBase,groups)=>{const parts=children.map(child=>K.buildSplineSurface(child.data)),counts=parts.map(part=>part.indices.length/3),total=counts.reduce((a,b)=>a+b,0),masks=Array.from({length:groups},()=>new Uint8Array(Math.ceil(total/8)));let at=0;counts.forEach((count,index)=>{const mask=masks[index%groups];for(let f=at;f<at+count;f++)mask[f>>3]|=1<<(f&7);at+=count;});masks.forEach((mask,i)=>tag(owner,materialBase+i,mask));return {triangles:total,cells:children.reduce((n,child)=>n+K.buildSplineSurface.resolve(child.data).fills.length,0)};};
 // Crawler belts follow two closed stadium paths; stock shoes and rollers are
 // references, while their fabricated frames and body panels remain unique.
 const shoe=patch(reference,'Standard crawler shoe',transformed(beamCage(999,{stations:2,length:125,width:550,height:75,rise:0}),frame([0,0,-62.5])),[0,0,0],[0,0,0],37).owner,wheel=add('lathe','Shared crawler roller',reference,{angle:360}),wheelSection=cage(18),wheelQ={id:'q0',closed:true,first:'v0',segments:[]};wheelSection.sequences.push(wheelQ);[[130,-120,0],[180,-120,0],[195,-90,0],[195,90,0],[180,120,0],[130,120,0]].forEach((p,i)=>wheelSection.vertices['v'+i]=p);Object.keys(wheelSection.vertices).forEach((v,i,a)=>edge(wheelSection,v,a[(i+1)%a.length],[0,0,0],[0,0,0],wheelQ));source(wheel,wheelSection,'Crawler roller section');tag(wheel,40);
 for(const track of tracks){const count=Math.max(12,number(64)),radius=420,straight=3200,perimeter=straight*2+Math.PI*radius*2;for(let j=0;j<count;j++){let t=j/count*perimeter,y,z,angle;if(t<straight){y=radius;z=-1600+t;angle=0;}else if((t-=straight)<Math.PI*radius){angle=t/radius;y=radius*Math.cos(angle);z=1600+radius*Math.sin(angle);}else if((t-=Math.PI*radius)<straight){y=-radius;z=1600-t;angle=Math.PI;}else{t-=straight;angle=Math.PI+t/radius;y=radius*Math.cos(angle);z=-1600+radius*Math.sin(angle);}add('instance','Crawler shoe '+j,track,{object:shoe.hash},[0,y,z],[angle*180/Math.PI,0,0]);}for(let j=0;j<Math.max(3,number(10));j++)add('instance','Track support roller '+j,track,{object:wheel.hash},[0,0,-1500+j*300],[0,0,90]);}
 // Major silhouettes make the scene read as an excavator rather than a grid.
 for(const [name,parent,seed,options,position,rotation]of [
  ['Undercarriage closed box',chassis,895,{length:3500,width:2100,height:500,rise:20,stations:3},[0,350,-1750],[0,0,0]],
  ['Rotating house closed box',house,896,{length:2600,width:2100,height:1400,rise:35,stations:3},[0,50,-1300],[0,0,0]],
  ['Cab structural box',house,897,{length:1300,width:1000,height:1800,rise:50,stations:3},[-850,1050,-450],[0,0,0]],
  ['Main boom box',boom,900,{length:3100,width:540,height:620,rise:650,stations:7},[-270,-250,0],[-22,0,0]],
  ['Stick box',stick,901,{length:2300,width:410,height:500,rise:80,stations:6},[-200,-200,0],[28,0,0]],
  ['Counterweight shell',house,902,{columns:7,rows:5,width:2200,height:1150,rise:340},[-1100,200,-1100],[90,0,0]],
  ['Engine hood',house,903,{columns:6,rows:4,width:1900,height:1800,rise:280},[-950,850,-900],[90,0,0]],
  ['Cab roof',house,904,{columns:5,rows:4,width:1050,height:1400,rise:190},[-1350,2200,-350],[90,0,0]],
  ['Bucket rolled floor',bucket,905,{columns:7,rows:5,width:2100,height:1150,rise:620},[-1050,-500,0],[15,0,0]],
  ['Bucket backing closed box',bucket,906,{length:950,width:2100,height:400,rise:-200,stations:4},[0,-200,0],[0,0,0]],
  ['Cab side glazing',house,907,{columns:4,rows:4,width:1500,height:1100,rise:55},[-1345,500,1050],[0,90,0]]
 ]){const d=name.includes('box')?beamCage(seed,options):panelCage(seed,options);patch(parent,name,d,position,rotation,name.includes('glazing')?104:seed%32);}
 for(let i=0;i<7;i++)patch(bucket,'Forged bucket tooth '+i,beamCage(910+i,{stations:3,length:350,width:250-i%3*12,height:180,rise:30}),[(i-3)*300,-530,650],[-15,0,0],38+i%4);
 // Dense independently editable grill/cab/guard panels carry many source cages
 // and real per-cell material masks; all splines have distinct control positions.
 for(let i=0;i<number(12);i++){
  const owner=add('spline_patch','Dense grille / compound sheet '+i,i%2?house:chassis,{},[-1000+(i%4)*520,450+(i%3)*330,i%2?-1360:-1810],[0,0,0]),children=[];tag(owner,i*3);
  for(let j=0;j<64;j++){const seed=10000+i*101+j,d=panelCage(seed,{columns:j%4===0?4:2,rows:j%4===0?4:2,width:43+(j%5),height:32+(i+j)%7,rise:2+(i+j)%4,twist:(j%3-1)*2}),m=frame([(j%8)*52,Math.floor(j/8)*43,(j%5)*2]);children.push(source(owner,transformed(d,m),'Compound source '+i+'/'+j));}
  const cells=cellMasks(owner,children,32+i*5,32);summary.dense.push({hash:owner.hash,children:children.length,...cells});sourcePool.push(owner);handles.densePatch??=owner.hash;handles.denseChildSpline??=children[1].hash;handles.densePatchChildren??=children.map(n=>n.hash);
 }
 for(let i=0;i<number(600);i++){const parent=slots[i%slots.length],seed=20000+i,d=panelCage(seed);const {child}=patch(parent,'Formed sheet / welded panel '+i,d,[(i%5-2)*18,(i%3)*19,Math.floor(i/slots.length)*36],[i%4*90,i%7*11,(i%5-2)*4],i%64);handles.deepChild??=child.hash;}
 for(let i=0;i<number(240);i++)patch(i%3===0?boom:i%3===1?stick:chassis,'Variable-section structural member '+i,beamCage(30000+i),[(i%7-3)*115,(i*97)%1400,(i*191)%2800-300],[i%2?18:-12,(i%4)*90,0],32+i%32);
 for(let i=0;i<number(150);i++){
  const owner=add('spline_patch','Multi-sheet bracket / duct guard '+i,slots[(i*7)%slots.length],{},[(i%4)*26,40,(i%9)*35]),children=[];tag(owner,i%32);for(let j=0;j<3;j++)children.push(source(owner,transformed(panelCage(40000+i*7+j,{columns:3+(i+j)%3,rows:2+(i+j)%3,width:110+i%17*4,height:90+j*13,rise:7+(i+j)%11}),frame([j*130,0,j*12],[0,j*15,0])),'Independent folded sheet '+i+'/'+j));cellMasks(owner,children,32+i%64,3);sourcePool.push(owner);
 }
 // Unique plate stock and noncoincident circular cuts; nested cuts are ordinary
 // native Boolean dependencies, with some cutters referenced through Instances.
 const makeCut=(parent,seed,width,height,thickness,second=false)=>{const ex=add('extrude','Machining cut volume '+seed,parent,{offset:thickness*2.4},[width*(second?.27:.63),height*(second?.31:.57),-thickness*.7]),p=source(ex,profile(seed,Math.min(width,height)*(.11+(seed%5)*.006),{segments:4}),'Cutting contour '+seed);tag(ex,80+seed%16);handles.extrude??=ex.hash;handles.extrudeProfile??=p.hash;return ex;};
 for(let i=0;i<number(280);i++){
  const parent=slots[(i*11)%slots.length],nested=i>=number(200),width=140+(i%37)*3.73,height=90+(i%29)*2.21,thickness=14+(i%17)*.53,operation=!nested&&i>0&&i%17===0?'intersect':!nested&&i>0&&i%11===0?'union':'subtract',outer=add('boolean',(nested?'Nested bored clevis / mount ':operation==='subtract'?'Bored flange / mounting plate ':operation==='union'?'Welded boss and plate ':'Interference witness volume ')+i,parent,{op:operation},[(i%5)*22,80,(i%13)*19]),inner=nested?add('boolean','First machining stage '+i,outer,{op:'subtract'}):outer,base=patch(inner,'Unique plate stock '+i,beamCage(50000+i,{stations:2,length:thickness,width,height,rise:.5+(i%7)*.09}),[width/2,height/2,0],[0,0,0],32+i%32);
  makeCut(inner,60000+i,width,height,thickness);
  if(nested)makeCut(outer,61000+i,width,height,thickness,true);handles.boolean??=outer.hash;handles.booleanOperand??=base.owner.hash;if(nested)handles.deepBoolean??=outer.hash;sourcePool.push(outer);
 }
 for(let i=0;i<number(350);i++){
  const parent=i%3?hydraulics:electrical,name=i%3?'Hydraulic hose / formed tube ':'Electrical harness branch ',owner=add('sweep',name+i,parent,{movement:i%5?'tangent':'parallel'},[(i%13-6)*145,600+(i*137)%2400,(i*277)%4600-1700],[i%3*12,(i%4)*90,0]);
  source(owner,profile(70000+i,7+(i%23)*.43,{segments:4+i%3,inner:i%4===0?.68:0,oval:1+(i%7)*.04}),'Hose cross-section '+i);
  const path=source(owner,route(71000+i,350+i%41*22,45+i%29*6),'Routed cubic centerline '+i);tag(owner,i%3?64+i%16:96+i%16);sourcePool.push(owner);handles.sweep??=owner.hash;handles.hose??=owner.hash;handles.hosePath??=path.hash;
 }
 for(let i=0;i<number(180);i++){const owner=add('extrude','Unique gasket / flange / rib '+i,slots[(i*13)%slots.length],{offset:5+(i%31)*.7,'start cap':i%19!==0,'end cap':i%23!==0},[(i%6)*35,-45,(i%11)*27],[i%3*90,0,0]);source(owner,flangeProfile(80000+i),'Flange contour and bore '+i);tag(owner,i%3?32+i%32:64+i%16);sourcePool.push(owner);}
 for(let i=0;i<number(100);i++){const owner=add('lathe','Turned hydraulic gland / bearing bush '+i,i%2?hydraulics:chassis,{angle:i%13===0?270:360},[(i%11-5)*230,400+(i*131)%2300,(i*199)%4000-1800],[i%2*90,0,0]);source(owner,latheProfile(90000+i),'Turned-part section '+i);tag(owner,32+i%32);sourcePool.push(owner);handles.lathe??=owner.hash;}
 // Source families contain different constituent panels, not cloned primitives.
 for(let i=0;i<number(40);i++){const family=add('group','Shared welded subassembly '+i,i%2?house:chassis,{},[(i%7-3)*280,300+(i*73)%1000,(i*251)%2600-1300]);for(let j=0;j<4;j++)patch(family,'Subassembly fabrication '+i+'/'+j,panelCage(100000+i*13+j,{columns:2+(i+j)%3,rows:2,width:90+(i%13)*5,height:70+j*11,rise:8+i%9}),[j*105,0,j%2*25],[0,j*13,0],i+j);assemblyPool.push(family);}
 for(let i=0;i<number(180);i++){const owner=add('symmetry','Mirrored bracket / reinforcement family '+i,slots[(i*17)%slots.length],{X:true,Y:false,Z:i%19===0},[0,(i%7)*25,(i%11)*31]),ref=assemblyPool[i%assemblyPool.length];add('instance','Referenced asymmetric fabrication '+i,owner,{object:ref.hash},[-65-i%9*4,0,0]);handles.symmetry??=owner.hash;}
 const hardware=['bolt','nut','washer'].map((type,i)=>{const n=add(type,'Standard '+type+' reference',reference,type==='bolt'?{type:'DIN 912',size:'M8',length:30,'angle approximation':28}:{size:'M8','angle approximation':28});tag(n,32+i*7);return n;});
 for(let i=0;i<number(300);i++){const parent=i%2?tracks[i%2]:slots[i%slots.length],n=add('instance','Installed standard fastener '+i,parent,{object:hardware[i%3].hash},[(i%8-3.5)*95,(i*37)%540,(i*89)%2600-1300],[i%3*90,0,0]);handles.instance??=n.hash;handles.instanceSource??=hardware[i%3].hash;}
 for(let i=0;i<number(30);i++){const owner=add('cloner','Fastener row / radial bolt circle '+i,slots[(i*3)%slots.length],{type:i%2?'radial':'matrix',count:5,radius:45+i%7*3,'count x':3,'count y':1,'count z':1,'spacing x':35+i%9,'spacing y':1,'spacing z':1,seed:i+1},[0,35,0]),input=add('instance','Linked fastener source '+i,owner,{object:hardware[i%3].hash});handles.cloner??=owner.hash;handles.clonerSource??=input.hash;}
 const representative=add('group','Tooling and core-family representatives',house,{},[0,250,-300]);
 for(const [type,params]of [['cube',{'size x':87,'size y':23,'size z':61}],['cylinder',{diameter:44,height:79,'angle approximation':17}],['tube',{'outer diameter':52,'inner diameter':39,height:90,'angle approximation':17}],['sphere',{diameter:38,'angle approximation':17}],['capsule',{diameter:30,'cylinder height':42,'total height':72,'angle approximation':17}],['square',{'side 1':58,'side 2':39}],['circle',{diameter:41,'angle approximation':17}],['polyhedron',{faces:7,diameter:45}],['text',{text:'FRAME / ENGINEERING','angle approximation':16}],['helix',{'start diameter':19,'end diameter':23,pitch:9,turns:4,'angle approximation':16}],['gear',{teeth:19,module:1.7,'bore diameter':8,'angle approximation':16}],['pulley',{profile:'GT2',teeth:27,'bore diameter':8,'angle approximation':16}]]){const n=add(type,'Tooling '+type,representative,params,[(objects.length%6)*110,0,Math.floor(objects.length%30/6)*110]);tag(n,32+objects.length%32);if(type==='cube')handles.primitive=n.hash;}
 const free=source(representative,flangeProfile(123457),'Editable service gasket profile',[120,40,0]);handles.freeSpline=free.hash;
 for(const [type,params,unitScale]of [['car',{'color preset':'yellow'},.018],['tree',{type:'oak'},.012],['human',{type:'man',pose:'stand'},.045]]){if(type==='car')params['color preset']='gold';const n=add(type,'Scale-reference '+type,root,params,[-2900,0,(objects.length%3)*250-1500]);n.matrix[0]*=unitScale;n.matrix[4]*=unitScale;n.matrix[8]*=unitScale;}
 const camera=add('render','Assembly inspection camera',root,{renderer:'Viewport','resolution x':1280,'resolution y':900},[-5200,3900,-6500]);camera.enabled=false;handles.camera=camera.hash;add('target','Inspection target',root,{object:camera.hash},[0,1800,1600]);add('infinite','Assembly key light',root,{intensity:100,'temperature K':6500,'angular size':30});
 // Remaining budget installs references throughout the engineering assemblies.
 // Repeated stock hardware is instanced; unique fabricated parts stay authored.
 let filler=0;while(objects.length<count){const parent=slots[(filler*19)%slots.length],hardwareCopy=filler%5<3,ref=hardwareCopy?hardware[filler%3]:filler%5===3?sourcePool[(filler*31)%sourcePool.length]:assemblyPool[(filler*7)%assemblyPool.length],n=add('instance',(hardwareCopy?'Installed bolt / washer / nut ':'Referenced fabricated part ')+filler,parent,{object:ref.hash},[(filler%9-4)*57,18+(Math.floor(filler/9)%4)*49,(filler*43)%860-430],[filler%3*90,(filler%7)*15,0]);if(!hardwareCopy&&filler%11===0)tag(n,32+filler%32);filler++;}
 if(objects.length!==count)throw Error('Engineering authoring budget exceeded: '+objects.length+' > '+count);
 // Repeated standard contours (for example equal-size bores) are native spline
 // Instances too, rather than silently duplicated editable control networks.
 const cages=new Map();let referencedContours=0;for(const n of objects){if(n.type!=='spline'||!n.data)continue;const key=createHash('sha256').update(JSON.stringify(n.data)).digest('hex'),prior=cages.get(key);if(prior){n.type='instance';n.params={object:prior.hash};n.name='Referenced '+n.name;delete n.data;referencedContours++;}else cages.set(key,n);}
 const counts=Object.fromEntries([...new Set(objects.map(n=>n.type))].map(type=>[type,objects.filter(n=>n.type===type).length]));handles.material=materials[3].uid;handles.texturedMaterial=materials[35].uid;
 const metadata={version:3,generatorRevision:4,kind:'engineering assembly',count,counts,handles,objects:objects.map(({hash,type,name,parent})=>({hash,type,name,parent})),materials:128,textures:64,textureSize:512,authoredPolygons:0,stockPolygonObjects:3,complexity:{authoredCages:cages.size,referencedContours,cageVertices:[...cages.values()].reduce((n,c)=>n+Object.keys(c.data.vertices).length,0),cageSegments:[...cages.values()].reduce((n,c)=>n+Object.keys(c.data.segments).length,0),distinctControlGraphSignatures:summary.graphs.size,distinctCageGeometry:cages.size,densePatches:summary.dense},booleanOperations:Object.fromEntries(['subtract','union','intersect'].map(op=>[op,objects.filter(n=>n.type==='boolean'&&n.params.op===op).length])),targetDisplayTriangles:[1000000,3000000],description:'Stylized excavator-like engineering workload; approximate fabrication assemblies, not dimensioned product CAD. Unique curved sheets, variable-section members, routed pipes/wires and nested cuts dominate. Standard hardware and repeated standard contours use native Instances.'};
 return {objects,tags,materials,textures,metadata};
}

export function ensureEngineeringScene(options) {
  return ensureZoo('engineering', buildEngineeringScene, metadata =>
    '# Engineering assembly stress scene\n\n'+metadata.description+'\n\nExactly '+metadata.count+' authored objects,128materials and64embedded512×512textures. All display geometry is regenerated from native authoring.\n', options);
}

if (isMainModule(import.meta.url)) await zooCLI(ensureEngineeringScene);

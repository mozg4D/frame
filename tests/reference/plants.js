// Frozen JS oracle from 99c68fe. Tests only. Runtime changes belong in the C++ core.
const FramePlants=(()=>{
// The Tree type choice order is part of its animation format.
const presets={
  oak:   {height:10000,trunks:1,spread:86,'conifer shape':0,branching:76,crookedness:61,'trunk thickness':74,seed:29},
  poplar:{height:17000,trunks:1,spread:19,'conifer shape':0,branching:79,crookedness:29,'trunk thickness':43,seed:63},
  bush:  {height:2900,trunks:7,spread:95,'conifer shape':0,branching:83,crookedness:66,'trunk thickness':23,seed:14},
  spruce:{height:12000,trunks:1,spread:47,'conifer shape':100,branching:74,crookedness:18,'trunk thickness':41,seed:38},
  pine:  {height:15500,trunks:1,spread:68,'conifer shape':100,branching:55,crookedness:47,'trunk thickness':49,seed:52},
  birch: {height:13000,trunks:1,spread:41,'conifer shape':0,branching:69,crookedness:24,'trunk thickness':31,seed:75,'leaf slenderness':65},
  palm:  {height:8500,trunks:1,spread:65,'conifer shape':0,branching:46,crookedness:37,'trunk thickness':43,seed:91},
  willow:{height:9500,trunks:1,spread:96,'conifer shape':0,branching:93,crookedness:65,'trunk thickness':69,seed:81,'leaf slenderness':86}
};
const garden={
  fern:['Fern',850],shrub:['Shrub',1250],grass:['Grass',310],
  'tall-grass':['Tall Grass',1450],daisy:['Daisies',520],poppy:['Poppies',730],
  lavender:['Lavender',840],iris:['Irises',695]
};
const rows=[['spruce','pine','oak','birch','poplar','palm','bush','willow'],Object.keys(garden)];
const names={bush:'Large Bush',spruce:'Spruce',oak:'Oak',poplar:'Poplar',pine:'Pine',birch:'Birch',palm:'Palm',willow:'Willow',
  ...Object.fromEntries(Object.entries(garden).map(([id,[name]])=>[id,name]))};
const fields={type:['bush','spruce','oak','poplar','pine','birch','palm','willow',...rows[1]],detail:['procedural'],...presets.oak,
  growth:100,'day of year':172,'twig thickness':43,'leaf density':88,'leaf slenderness':40};
for(const id of Object.keys(presets))presets[id]={'leaf slenderness':fields['leaf slenderness'],...presets[id]};
for(const [id,[,height]] of Object.entries(garden))presets[id]={...presets.oak,height,seed:19};
Object.assign(presets.shrub,{trunks:6,spread:72,branching:58,'trunk thickness':16});
const percent={minimum:0,maximum:100,unit:'%',access:'read-write'};
const integer=(minimum,maximum)=>({minimum,maximum,integer:true,access:'read-write'});
const options={type:{access:'read-write'},detail:{access:'read-write'},height:{minimum:100,maximum:100000,unit:'mm',access:'read-write'},
  trunks:integer(1,8),spread:percent,'conifer shape':percent,branching:percent,crookedness:percent,'trunk thickness':percent,
  seed:integer(0,99999),growth:percent,'day of year':integer(1,365),'twig thickness':percent,'leaf density':percent,'leaf slenderness':percent};
function presetPatch(current,changes){
  const type=changes.type??current.type;
  return type!==current.type?{...presets[type],seed:current.seed,...changes}:changes;
}
function settings(p){
  return {form:p.type,height:p.height/1000,trunks:p.trunks,spread:p.spread,habit:p['conifer shape'],branching:p.branching,
    kink:p.crookedness,thickness:p['trunk thickness'],seed:p.seed,growth:p.growth,day:p['day of year'],
    twigThickness:p['twig thickness'],density:p['leaf density'],thinness:p['leaf slenderness']};
}
const isGround=form=>Object.hasOwn(garden,form);
const isFlower=form=>['daisy','poppy','lavender','iris'].includes(form);
const stagedFoliage=form=>form==='tall-grass'||isFlower(form);
const empty=params=>params.growth===0||isGround(params.type)&&params['leaf density']===0;
const geometryKey=p=>[p.form,p.height,p.trunks,p.spread,p.habit,p.branching,p.kink,p.thickness,p.seed,p.growth,isGround(p.form)?p.density:''].join('/');
const usesGardenFoliage=form=>form==='palm'||isGround(form)&&form!=='shrub';
function foliageKey(p){
  // Growth unfolds shoots in the mesh; flower cards select stages in a shared image.
  const parts=[p.form==='fern'?'pinnate':usesGardenFoliage(p.form)&&p.form!=='palm'?'grounded':'canopy',p.form,p.day];
  if(p.form==='palm')parts.push(p.density);
  if(!usesGardenFoliage(p.form))parts.push(p.habit,isGround(p.form)&&p.habit<=16?1:p.density,p.thinness,p.twigThickness);
  return parts.join('/');
}
const TAU = 2 * Math.PI, GOLDEN = Math.PI * (3 - Math.sqrt(5)), UP = [0,1,0];
const sat = x => Math.max(0,Math.min(1,x));
const lerp = (a,b,t) => a+(b-a)*t;
const ease = (a,b,x) => {const v=sat((x-a)/(b-a));return v*v*(3-2*v);};
const plus = (a,b) => [a[0]+b[0],a[1]+b[1],a[2]+b[2]];
const minus = (a,b) => [a[0]-b[0],a[1]-b[1],a[2]-b[2]];
const times = (a,k) => [a[0]*k,a[1]*k,a[2]*k];
const dot = (a,b) => a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
const cross = (a,b) => [a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]];
const norm = a => times(a,1/(Math.hypot(...a)||1));
const along = (p,axis,d) => [p[0]+axis[0]*d,p[1]+axis[1]*d,p[2]+axis[2]*d];
const mix3 = (a,b,t) => [lerp(a[0],b[0],t),lerp(a[1],b[1],t),lerp(a[2],b[2],t)];
const azimuth = a => [Math.cos(a),0,Math.sin(a)];
function noise(seed,id,channel) {
  let n=Math.imul(seed+1,0x369dea0f)^Math.imul(id+1,0x1f123bb5)^Math.imul(channel+11,0x05491333);
  n=Math.imul(n^(n>>>16),0x7feb352d); n=Math.imul(n^(n>>>15),0x846ca68b);
  return ((n^(n>>>16))>>>0)/4294967296;
}
const creaseLimit = 43.8, minCos = Math.cos(creaseLimit*Math.PI/180);
const sleevePatterns = new Map();
function sleevePattern(sides,rings) {
  const key=rings*32+sides;
  if(sleevePatterns.has(key))return sleevePatterns.get(key);
  const ids=[],ring=(j,i)=>j*sides+(i+sides)%sides;
  for(let j=0;j<rings-1;j++)for(let i=0;i<sides;i++){
    const mid=i+(j&1);
    ids.push(ring(j,i),ring(j,i+1),ring(j+1,mid),ring(j,i),ring(j+1,mid),ring(j+1,mid-1));
  }
  const pairs=[],open=new Map(),n=sides*rings;
  for(let t=0;t<ids.length;t+=3)for(let e=0;e<3;e++){
    const a=ids[t+e],b=ids[t+(e+1)%3],k=Math.min(a,b)*n+Math.max(a,b);
    if(open.has(k)){pairs.push(open.get(k),t);open.delete(k);}else open.set(k,t);
  }
  const pattern={ids:Uint16Array.from(ids),pairs:Uint16Array.from(pairs)};
  sleevePatterns.set(key,pattern);return pattern;
}
function openSleeve(points,radii,sides,grounded=false) {
  const last=points.length-1;
  const tangents=points.map((p,i)=>{
    if(i===0)return grounded?UP:norm(minus(points[1],p));
    if(i===last)return norm(minus(p,points[i-1]));
    return norm(plus(norm(minus(p,points[i-1])),norm(minus(points[i+1],p))));
  });
  const rings=points.map((p,i)=>({p,r:radii[i],axis:tangents[i]}));
  const pattern=sleevePattern(sides,rings.length);
  const pos=new Float64Array(rings.length*sides*3);
  let u=norm(cross(Math.abs(tangents[0][0])<0.8?[1,0,0]:UP,tangents[0]));
  for(let i=0;i<rings.length;i++){
    const {p,r,axis}=rings[i];
    u=norm(along(u,axis,-dot(u,axis)));
    const v=cross(axis,u);
    for(let j=0;j<sides;j++){
      const phase=TAU*(j+(i&1)*0.5)/sides,c=r*Math.cos(phase),s=r*Math.sin(phase);
      const at=(i*sides+j)*3;
      for(let k=0;k<3;k++)pos[at+k]=p[k]+u[k]*c+v[k]*s;
    }
  }
  return {pos,pattern};
}
function shadeSleeve(surface,scale) {
  const {ids,pairs}=surface.pattern,pos=Float32Array.from(surface.pos,x=>x*scale);
  const face=new Float32Array(ids.length);
  for(let t=0;t<ids.length;t+=3){
    const a=ids[t]*3,b=ids[t+1]*3,c=ids[t+2]*3;
    const dx=pos[b]-pos[a],dy=pos[b+1]-pos[a+1],dz=pos[b+2]-pos[a+2];
    const ex=pos[c]-pos[a],ey=pos[c+1]-pos[a+1],ez=pos[c+2]-pos[a+2];
    const x=dy*ez-dz*ey,y=dz*ex-dx*ez,z=dx*ey-dy*ex,inv=1/Math.hypot(x,y,z);
    face[t]=x*inv;face[t+1]=y*inv;face[t+2]=z*inv;
  }
  let worst=1;
  for(let i=0;i<pairs.length;i+=2){
    const a=pairs[i],b=pairs[i+1];
    worst=Math.min(worst,face[a]*face[b]+face[a+1]*face[b+1]+face[a+2]*face[b+2]);
  }
  return {pos,ids,worst};
}
function appendSleeve(mesh,points,radii) {
  mesh.sleeves.push({points,radii,surface:openSleeve(points,radii,6)});
}
function sampleStem(path,t) {
  const x=sat(t)*(path.length-1),i=Math.min(path.length-2,Math.floor(x));
  return mix3(path[i],path[i+1],x-i);
}
function makePlantPreview(sleeves,cardPoints,cardUV,footprints,scale,wood){
  const positions=[],uvs=[],triangles=[];
  const vertex=(point,uv,units=scale)=>{
    const id=positions.length/3;
    positions.push(point[0]*units,Math.max(0,point[1])*units,point[2]*units);uvs.push(...uv);
    return id;
  };
  // Continuous tapered stems with fewer sections and sides at small projected sizes.
  for(const {points,radii,grounded} of sleeves){
    const last=points.length-1,steps=last>=5?[0,Math.round(last/2),last]:[0,last];
    const axis=norm(minus(points[last],points[0])),side=norm(cross(Math.abs(axis[0])<0.8?[1,0,0]:UP,axis));
    const other=cross(axis,side),base=positions.length/3,start=points[0],circumference=TAU*radii[0];
    for(const i of steps)for(let j=0;j<=3;j++){
      const a=j%3*TAU/3,p=along(along(points[i],side,Math.cos(a)*radii[i]),other,Math.sin(a)*radii[i]);
      if(!i&&grounded)p[1]=0;
      vertex(p,[j/3,dot(minus(points[i],start),axis)/circumference]);
    }
    for(let i=1;i<steps.length;i++)for(let j=0;j<3;j++){
      const a=base+(i-1)*4+j,b=a+4;
      triangles.push([a,a+1,b+1,0],[a,b+1,b,0]);
    }
  }
  // Sample across the whole crown and retain the original card footprint.
  const cards=footprints.length,count=Math.min(cards,28);
  for(let i=0;i<count;i++){
    const corners=footprints[Math.floor((i+.5)*cards/count)],base=positions.length/3;
    for(const j of corners){
      const at3=j*3,at2=j*2;
      vertex(cardPoints.slice(at3,at3+3),cardUV.slice(at2,at2+2),1);
    }
    triangles.push([base,base+1,base+2,wood],[base,base+2,base+3,wood]);
  }
  const floats=new Float32Array(triangles.length*27),words=new Uint32Array(floats.buffer);
  for(let i=0;i<triangles.length;i++){
    const [a,b,c,face]=triangles[i],point=id=>positions.slice(id*3,id*3+3),pa=point(a);
    const n=norm(cross(minus(point(b),pa),minus(point(c),pa)));
    for(const [j,id] of [a,b,c].entries()){
      const at=i*27+j*9;floats.set(point(id),at);floats.set(n,at+3);floats.set(uvs.slice(id*2,id*2+2),at+6);words[at+8]=face;
    }
  }
  return floats;
}
function makePlant(p,withPreview=false) {
  const mesh={sleeves:[],cards:[]};
  const age=(p.growth??100)/100,ground=isGround(p.form),fern=p.form==='fern';
  if(!age||ground&&!p.density)return {nativeExact:true,vertexCount:0,triangleCount:0,vertices:new Float32Array(),indices:new Uint32Array(),uv:new Float32Array(),ranges:[]};
  const rand=(i,k)=>noise(p.seed,i,k);
  const n=p.trunks,spread=p.spread/100,h=p.habit/100,b=p.branching/100,kink=p.kink/100,thick=p.thickness/100;
  const broad=1-ease(0.32,0.89,h),pine=ease(0.16,0.86,h);
  const clump = n>1 ? 1-1/n : 0;
  function leafFan(root,heading,size,width,id,layer,exposure) {
    const slope=lerp(-.46,.88,rand(id,83))+.20*exposure;
    const direction=[heading[0],slope,heading[2]];
    // Distribute fixed normals between the zenith and the crown's outward slopes.
    const roll=(rand(id,84)<.5?-1:1)*Math.acos(lerp(.48,.98,rand(id,88)));
    const arch=(.13+.055*rand(id,85))*(rand(id,86)<.24?-1:1);
    card(root,direction,size,width,roll,arch,(rand(id,87)-0.5)*0.28,layer,id);
  }
  function card(root,direction,length,width,roll,bend,twist,layer,id) {
    const f=norm(direction),horizontal=Math.abs(f[1])>0.9999?azimuth(rand(id,95)*TAU):norm(cross(UP,f));
    const upper=norm(cross(f,horizontal)),side=plus(times(horizontal,Math.cos(roll)),times(upper,Math.sin(roll)));
    const normal=norm(cross(f,side));
    const spans=2*Math.min(3,Math.max(1,Math.ceil(Math.atan(4*Math.abs(bend))/(fern?Math.PI/12:Math.PI/7))));
    // Match cup sign to bend so arch and cup reinforce rather than cancel into a flat card.
    const cup=fern||p.form==='palm'?0:(bend<0?-1:1)*(layer>=2?.035+.045*rand(id,96):.045+.075*rand(id,96));
    mesh.cards.push(...root,layer,...times(f,length),spans,
      ...times(side,length*width),length*twist,...times(normal,length*bend),length*cup);
  }
  const patch=ground&&!fern&&p.form!=='shrub';
  const patchCards=[],patchStages=[];
  if(patch){
    const grass=p.form==='grass',flower=isFlower(p.form);
    const maxClumps=grass?16:9,count=Math.ceil(p.density/100*maxClumps);
    const phase=rand(0,1)*TAU,span=grass?1.8:p.form==='iris'?.84:1.0;
    for(let id=0;id<count;id++){
      // A fixed low-discrepancy sequence keeps established clumps as Density rises.
      const x=((rand(0,20)+.754877666*id)%1-.5)*span,z=((rand(0,21)+.569840291*id)%1-.5)*span;
      const root=[x,0,z],start=.12*rand(id,12),stage=sat((age-start)/(1-start));
      const height=id?lerp(.62,.96,rand(id,4))*(flower?.69+.31*stage:1):1,angle=phase+id*GOLDEN;
      const width=(grass?.63:p.form==='iris'?.45:.41)*(.85+.28*rand(id,5));
      for(let side=0;side<2;side++){
        const across=times(azimuth(angle+side*Math.PI/2),width/2);
        const top=along(along(root,UP,height),azimuth(angle+1),height*(flower?lerp(.02,.10,stage):.14)*(rand(id,7)-.27));
        patchCards.push(minus(root,across),plus(root,across),plus(top,across),minus(top,across));
        patchStages.push(stage<.32?0:stage<.57?1:stage<.78?2:3);
      }
    }
  }else if(fern){
    const count=Math.ceil(14*p.density/100);
    for(let i=0;i<count;i++){
      const dir=azimuth(i*GOLDEN+rand(3,1)*TAU+(rand(i,1)-.5)*.45);
      const tier=(i*.618033989+.18)%1,root=times(dir,.012+.018*rand(i,2));
      const open=ease(.035+.13*tier,.76+.17*tier,age);
      const elevation=lerp(1.36+.12*tier,Math.atan(lerp(.075,1.32,tier)),open);
      const heading=[dir[0]*Math.cos(elevation),Math.sin(elevation),dir[2]*Math.cos(elevation)];
      const length=lerp(1.17,.85,tier)*(.91+.17*rand(i,3))*lerp(.64+.30*tier,1,open);
      card(root,heading,length,lerp(.075,.31,open),(rand(i,5)-.5)*.53,lerp(.06,.19,open),
        (rand(i,6)-.5)*.12*open,i%2,i);
    }
  }else if(p.form==='shrub'){
    const shoots=Math.max(1,Math.ceil(n*p.density/100));
    const sprays=Math.max(1,Math.ceil((5+5*b)*p.density/100)),phase=rand(3,1)*TAU;
    for(let i=0;i<shoots;i++){
      const angle=phase+i*GOLDEN,ring=Math.sqrt((rand(3,2)+i*.754877666)%1);
      const base=times(azimuth(angle),ring*(.12+.22*spread));
      for(let j=0;j<sprays;j++){
        const id=103+i*64+j,bearing=angle+j*GOLDEN+(rand(id,2)-.5)*.55;
        const root=along(base,azimuth(bearing),.025+.065*rand(id,3));
        const open=ease(.04+.13*rand(id,4),.70+.23*rand(id,6),age);
        const tall=.65+.31*rand(id,5)+.12*(1-ring),reach=(.20+.51*spread)*(.46+.62*rand(id,7)+.16*ring);
        const out=azimuth(angle+.95*Math.sin(bearing-angle));
        const slope=lerp(1.40,Math.atan2(tall,reach),open),horizontal=Math.cos(slope);
        const heading=[out[0]*horizontal,Math.sin(slope),out[2]*horizontal];
        const vigor=lerp(.54+.40*rand(id,8),1,open),length=j===0?1:.43+.48*rand(id,9);
        card(root,heading,Math.hypot(tall,reach)*vigor*length,lerp(.13,.32,open),
          (rand(id,10)-.5)*1.38,(.125+.065*kink)*open,.09*(rand(id,11)-.5),j%2,id);
      }
    }
  }
  else for(let stem=0;stem<n;stem++){
    const id=100+stem*4000,phase=rand(11,1)*TAU+stem*GOLDEN+(rand(id,2)-0.5)*0.32;
    const rad=azimuth(phase),side=azimuth(phase+Math.PI/2);
    const ring=n===1?0:Math.sqrt(stem/(n-1));
    const leader=stem===0?1:lerp(0.71,0.96,rand(id,3))*(1-0.15*ring*broad*spread);
    const dome=lerp(0.92,0.72,ring*ring)*(0.97+0.055*rand(id,7));
    const stature=lerp(leader,dome,broad*spread*clump);
    const top=stature*lerp(0.87,0.995,pine);
    const spreadBase=n===1?0:(0.014+0.083*spread)*ring;
    const base=times(rad,spreadBase);
    const lean=(n===1?0.025+0.12*spread*spread*broad:0.036+ring*(0.14+(0.42+0.19*broad)*spread))*(1-0.55*pine);
    const wobble=(0.005+0.043*kink)*(p.form==='pine'?.82:1-.72*pine);
    const stemRadius=(p.form==='pine'?.019*(.51+thick):.012+.028*thick)*stature*lerp(.38,1,age)/Math.sqrt(1+.39*(n-1));
    const path=[],radii=[],steps=n===1?7:5;
    for(let j=0;j<=steps;j++){
      const t=p.form==='palm'&&j>=steps-2?1-[.14,.065,0][j-steps+2]:j/steps,elbow=Math.sin(Math.PI*t)*(2*rand(id,5)-1)+0.42*Math.sin(TAU*t)*(2*rand(id,6)-1);
      const joint=0.024*kink*(1-0.74*pine)*Math.sin(Math.PI*t)*stature;
      let point=along(base,rad,lean*t*(0.55+0.45*t)+wobble*Math.sin(Math.PI*t)*(2*rand(id,4)-1)+joint*(2*rand(id+20,j)-1));
      point=along(point,side,wobble*elbow+joint*(2*rand(id+21,j)-1));point[1]=top*t;
      path.push(point);
      const taper=p.form==='palm'?(.74+.26*(1-t)**5)*(1-.97*ease(.85,1,t)):.055+.945*(1-t)**0.82;
      radii.push(stemRadius*taper*(1+0.13*(1-t)**7));
    }
    mesh.sleeves.push({points:path,radii,grounded:true,surface:openSleeve(path,radii,6,true)});
    if(p.form==='palm'){
      for(let i=0;i<23;i++){
        const tier=i/22,angle=phase+i*GOLDEN,dir=azimuth(angle);
        dir[1]=lerp(-.62,1.20,tier**1.5)+(rand(i,53)-.5)*.37;
        const length=(.37+.25*spread)*lerp(1.10,.62,tier)*(.86+.25*rand(i,54));
        card(sampleStem(path,.81+.17*tier),dir,length,.40,(rand(i,55)-.5)*.80,.35-.07*tier,.09*(rand(i,56)-.5),i%2,i);
      }
      const spear=azimuth(phase+.8);spear[1]=4;
      card(path.at(-2),spear,.21,.17,.18,.06,.01,1,id+2300);
      continue;
    }
    const narrow=1-spread, multi=1/Math.sqrt(1+0.40*(n-1));
    if(broad>0.025){
      const limbs=Math.max(1,Math.round((5+8*b)*broad/(1+0.52*(n-1))));
      for(let i=0;i<limbs;i++){
        const limb=id+60+48*i,q=(i+0.23+0.42*rand(limb,0))/limbs;
        const t=lerp(n===1?0.22:0.12,0.91,q),start=sampleStem(path,t);
        const mature=ease(0.035+0.41*t,0.35+0.47*t,age);
        if(mature<0.055)continue;
        const spiral=phase+(i+1)*GOLDEN+(rand(limb,1)-0.5)*0.75;
        const a=spiral+clump*ring*0.72*Math.sin(phase-spiral);
        const radial=azimuth(a),across=azimuth(a+Math.PI/2);
        const crown=(0.45+0.55*Math.sin(Math.PI*(0.17+0.78*q))**0.8)*(1-0.27*q);
        const reach=(0.075+0.57*spread)*crown*(0.83+0.29*rand(limb,4))*stature*(0.72+0.28*multi)*broad*mature;
        const rise=(0.12+0.25*narrow+0.16*rand(limb,3)+0.13*spread*(1-clump)*(i%3===1?1:0))*(1-0.44*q)*stature*broad*mature;
        const crooked=(rand(limb,5)-0.5)*0.72*kink, limbPath=[],limbR=[];
        const r=stemRadius*(0.57-0.33*t)*(0.8+0.28*rand(limb,6))*Math.sqrt(broad)*mature;
        for(let j=0;j<=3;j++){
          const u=j/3,at=along(along(start,radial,reach*u),across,reach*crooked*Math.sin(Math.PI*u));
          at[1]+=rise*(1.16*u-0.16*u*u+0.13*Math.sin(TAU*u)*spread)-(p.form==='willow'?.30*reach*u*u:0);
          limbPath.push(at);limbR.push(r*(1-0.91*u)**0.9);
        }
        appendSleeve(mesh,limbPath,limbR);
        const sprays=Math.round((5+7*b)*(0.79+0.21*multi));
        for(let j=0;j<sprays;j++){
          const bud=limb+j+10,f=(j+0.38+0.28*rand(bud,1))/sprays;
          const onset=lerp(0.20,1,f),anchor=sampleStem(limbPath,onset);
          const da=(j%2?1:-1)*(0.28+0.96*rand(bud,2))*(1-0.26*f);
          const dir=azimuth(a+da);
          const size=(0.165+0.15*spread)*(0.72+0.44*rand(bud,4))*(1-0.24*q)*stature*(0.80+0.20*multi)*broad*mature;
          leafFan(anchor,dir,size,0.39+rand(bud,6)*0.20,bud,rand(bud,10)<0.5?0:1,0.18+0.72*f);
          // Two neighbouring buds form a leaf cluster with different tip heights.
          if(j%3===1 && b>0.35){
            const tip=sampleStem(limbPath,Math.min(1,onset+0.065));
            leafFan(tip,azimuth(a+da+(j%2?0.68:-0.68)),size*0.71,0.47,bud+9000,j%2,0.87);
          }
        }
        if(spread*broad>0.38&&(n<=2?i%2===0:stem===0&&i===1)&&q<0.88){
          const fork=limb+34,base=sampleStem(limbPath,0.43),turn=a+(i%4?1:-1)*(0.69+0.32*rand(fork,0));
          const dir=azimuth(turn),length=reach*(0.61+0.21*rand(fork,1)),top=along(base,dir,length);
          top[1]+=(0.78+0.48*rand(fork,2))*rise;const mid=mix3(base,top,0.54);mid[1]-=0.035*length;
          const forkPath=[base,mid,top];appendSleeve(mesh,forkPath,[r*0.49,r*0.29,r*0.065]);
          for(let j=0;j<5;j++){
            const bid=fork+j+1,root=sampleStem(forkPath,0.22+0.18*j),out=azimuth(turn+(j%2?1:-1)*(0.32+0.52*rand(bid,3)));
            leafFan(root,out,(0.185+0.095*rand(bid,5))*stature*broad*mature,0.46,bid,j%2,0.38+0.11*j);
          }
        }
      }
      const apex=Math.round((5+6*b)*broad*(0.44+0.56*multi));
      for(let j=0;j<apex;j++){
        const bud=id+760+j,a=phase+j*GOLDEN,anchor=sampleStem(path,lerp(0.67,1,(j+0.5)/apex));
        leafFan(anchor,azimuth(a),(0.16+0.11*spread)*(0.8+0.4*rand(bud,2))*stature*broad*lerp(0.22,1,age),
          0.47,bud,rand(bud,3)<0.5?0:1,0.84);
      }
      // Inward and tangential side buds overlap neighbouring canes under the shrub's outer canopy.
      if(n>1&&stem>0)for(let j=0;j<Math.round((3+2*b)*broad);j++){
        const bud=id+840+j,t=0.47+0.089*j,heading=phase+Math.PI+(j%2?1:-1)*(0.47+0.83*rand(bud,0));
        leafFan(sampleStem(path,t),azimuth(heading),(0.19+0.11*spread)*stature*broad*lerp(0.12,1,age),0.51,bud,j%2,0.34);
      }
      if(n>1)for(let j=0;j<Math.round((4+2*b)*broad);j++){
        const bud=id+820+j,at=lerp(0.09,0.55,(j+0.4)/6),dir=azimuth(phase+(j%2?1:-1)*(0.32+0.88*rand(bud,0)));
        leafFan(sampleStem(path,at),dir,(0.22+0.22*spread)*broad*stature*lerp(0.16,1,age),0.51,bud,j%2,0.38);
      }
    }
    if(p.form==='pine'&&pine>.025){
      const tiers=Math.round(4+4*b),crownBase=lerp(.22,.45,age);
      for(let i=0;i<tiers;i++){
        const q=i/(tiers-1),tier=id+1200+i*90,level=lerp(crownBase,.94,q);
        const rays=Math.round(lerp(4.8,3.4,q)+rand(tier,1));
        for(let j=0;j<rays;j++){
          const bud=tier+j*12,angle=phase+i*GOLDEN+TAU*(j+.34*(rand(bud,1)-.5))/rays;
          const t=level+(rand(bud,2)-.5)*.064,start=sampleStem(path,t);
          const mature=lerp(.18,1,ease(.08+.24*t,.42+.35*t,age));
          const reach=(.145+.205*spread)*(.85+.27*Math.sin(Math.PI*q)-.55*q*q)*(.71+.48*rand(bud,3))*stature*mature;
          const dir=azimuth(angle),sweep=azimuth(angle+(rand(bud,4)-.5)*.78);
          const elbow=along(start,dir,.44*reach),tip=along(elbow,sweep,.56*reach);
          elbow[1]+=reach*lerp(-.17,.13,q);tip[1]+=reach*(.13+.20*q+.14*rand(bud,5));
          const radius=stemRadius*lerp(.34,.12,q)*mature;
          const bough=[start,mix3(mix3(start,elbow,.5),mix3(elbow,tip,.5),.5),tip];
          appendSleeve(mesh,bough,[radius,radius*.54,radius*.10]);
          // Old boughs expose wood near the trunk and support fans of needles at their tips.
          for(let k=0;k<4;k++){
            const f=[.38,.59,.81,1][k],at=sampleStem(bough,f);
            const heading=azimuth(angle+[.81,-.82,.49,-.30][k]+(rand(bud+k,6)-.5)*.53);
            heading[1]=.14+.45*q+.29*rand(bud+k,7);
            card(at,heading,reach*(.46+.21*rand(bud+k,8)),.43+(k%2)*.055,(k%2?1:-1)*(.28+.52*rand(bud+k,9)),
              -.16-.023*rand(bud+k,10),.027,2+k%2,bud+k);
          }
        }
      }
      for(let i=0;i<6;i++){
        const heading=azimuth(phase+GOLDEN*i);heading[1]=1.1+.18*i;
        card(sampleStem(path,.94+i*.01),heading,.14*stature*lerp(.26,1,age),.38,(i%2?1:-1)*(.16+.18*rand(id+2400+i,3)),-.145,.04,2+i%2,id+2400+i);
      }
    }else if(pine>0.025){
      const tiers=Math.max(2,Math.round((6+8*b)*pine/(1+0.25*(n-1)))),spruce=p.form==='spruce';
      const sapling=spruce?1-ease(.16,.60,age):0;
      // A growing leader adds whorls at its tip above established lower branches.
      const visible=spruce?lerp(Math.min(tiers,1.85+1.65*ease(0,.09,age)),tiers,ease(0,.82,age)):tiers;
      for(let i=0;i<visible;i++){
        const tier=id+1200+i*103,q=Math.min(1,(i+.18)/visible),t=lerp(spruce?.155:.44,.989,q);
        const mature=spruce?ease(0,.90,visible-i):ease(.02+.29*t,.30+.40*t,age);
        if(mature<0.045)continue;
        const rays=Math.max(3,Math.round((4+3.5*b-q*2+(spruce?1.4*q*q:0))/(1+.13*(n-1))));
        for(let j=0;j<rays;j++){
          const bud=tier+3*j,at=t+(rand(bud,0)-0.5)*0.049;
          const angle=phase+i*GOLDEN+TAU*(j+0.24*(rand(bud,1)-0.5))/rays;
          const anchor=sampleStem(path,at),dir=azimuth(angle);
          dir[1]=(spruce?lerp(-.16,.16,q**3)+(.58+.30*q)*sapling:lerp(.11,.66,q*q))+.12*(rand(bud,2)-.5);
          const crown=spruce?(1-.89*q)**.78:.70+.32*Math.sin(Math.PI*q)-.63*q**5;
          const size=(0.14+0.45*spread)*crown*(0.87+0.22*rand(bud,3))*stature*pine*mature;
          const roll=(j%2?1:-1)*(spruce?.09+.21*rand(bud,5):.14+.28*rand(bud,5));
          const bend=-(.145+.055*rand(bud,7));
          card(anchor,dir,size,0.44+(rand(bud,4)-0.5)*0.14,roll,
            bend,0.08*(rand(bud,6)-0.5),2+(j+i)%2,bud);
          const fans=(b>0.54&&q<0.95&&rand(bud,11)<multi)?2:(b>0.19&&rand(bud,12)<0.41+0.59*multi?1:0);
          for(let k=0;k<fans;k++){
            const f=k===0?0.25:0.48,forward=norm(dir),horizontal=norm(cross(UP,forward));
            const side=plus(times(horizontal,Math.cos(roll)),times(cross(forward,horizontal),Math.sin(roll)));
            const origin=along(along(anchor,forward,size*f),norm(cross(forward,side)),bend*size*4*f*(1-f));
            const sign=(j+k)%2?1:-1,lateral=azimuth(angle+sign*(0.40+0.41*rand(bud,k+8)));
            lateral[1]=lerp(spruce?-.27:-.53,spruce?.07:.35,q)+.58*sapling+.11*(rand(bud,k+14)-.5);
            card(origin, lateral, size * (k ? 0.63 : 0.80) * (1 - .58 * sapling), 0.49,
              sign * (spruce?.11 + .23 * rand(bud, k + 9) : .18 + .30 * rand(bud, k + 9)),
              -(.132 + .042 * rand(bud, k + 12)),
              sign * (.045 + .035 * rand(bud, k + 13)),
              2 + (j + i + k + 1) % 2,
              bud + k + 1
            );
          }
        }
      }
      for(let j=0;j<(spruce?8:5);j++){
        const dir=azimuth(phase+j*GOLDEN);dir[1]=1.25+(j%5)*.47;
        const at=lerp(.921+j*.010,.62+j*.046,sapling);
        const size=lerp(.085*lerp(.19,1,age),.15,sapling)*stature*pine;
        const tid=id+2450+j;
        card(sampleStem(path,at),dir,size,.31,(j%2?1:-1)*(.10+.18*rand(tid,5)),-(.125+.03*rand(tid,6)),.04*(rand(tid,7)-.5),2+(j%2),tid);
      }
    }
  }
  // Section edges cross the full lamina. Both the spine and the silhouette
  // follow the arch, with an exact atlas corner on either side at mid-length.
  const positions=[],indices=[],uv=[],cardPoints=[],cardUV=[],cardIndices=[],footprints=[];
  let high=0;
  function measure(y){high=Math.max(high,y);}
  for(const shell of mesh.sleeves)for(let j=1;j<shell.surface.pos.length;j+=3)measure(shell.surface.pos[j]);
  for(const point of patchCards)measure(point[1]);
  const d=mesh.cards;
  for(let i=0;i<d.length;i+=16){
    const up=norm(cross(d.slice(i+4,i+7),d.slice(i+8,i+11))),spans=d[i+7],base=cardPoints.length/3;
    // Palm ribs follow a circular arc with the authored chord and midspan rise.
    const halfAngle=p.form==='palm'?2*Math.atan2(2*Math.hypot(d[i+12],d[i+13],d[i+14]),Math.hypot(d[i+4],d[i+5],d[i+6])):0;
    const sinHalf=Math.sin(halfAngle),cosHalf=Math.cos(halfAngle);
    function vertex(t,s,chord=t,bend=0){
      const u=t-s*.5,v=t+s*.5,warp=d[i+11]*s*t+d[i+15]*s*s;
      for(let k=0;k<3;k++){
        const x=d[i+k]+d[i+4+k]*chord+d[i+8+k]*s+d[i+12+k]*bend+up[k]*warp;
        cardPoints.push(x);if(k===1)measure(x);
      }
      cardUV.push(d[i+3]%2?v:u,1-(d[i+3]%2?u:v));
    }
    vertex(0,0);
    for(let j=1;j<spans;j++){
      const t=j/spans,r=2*Math.min(t,1-t),left=cardPoints.length/3;
      const angle=(2*t-1)*halfAngle;
      const chord=halfAngle?.5+.5*Math.sin(angle)/sinHalf:t;
      const bend=halfAngle?(Math.cos(angle)-cosHalf)/(1-cosHalf):4*t*(1-t);
      vertex(t,-r,chord,bend);vertex(t,r,chord,bend);
      if(j===1)cardIndices.push(base,left,left+1);
      else cardIndices.push(left-2,left,left-1,left-1,left,left+1);
    }
    const tip=cardPoints.length/3;
    vertex(1,0);cardIndices.push(tip-2,tip,tip-1);
    if(withPreview)footprints.push([base,base+spans-1,tip,base+spans]);
  }
  const heightMM=1000*p.height,scale=heightMM*age/high;
  for(const {surface,points,radii,grounded} of mesh.sleeves){
    let sides=6,shell=shadeSleeve(surface,scale);
    for(const count of [8,10,12,16]){
      if(shell.worst>=minCos)break;
      sides=count;shell=shadeSleeve(openSleeve(points,radii,sides,grounded),scale);
    }
    const offset=positions.length/3;
    for(const x of shell.pos)positions.push(x);
    // Staggered rings have different angular origins. Unwrap only the corners of seam triangles.
    const height=[0];
    for(let i=0;i<points.length-1;i++)height.push(height.at(-1)+Math.hypot(...minus(points[i+1],points[i])));
    const circumference=TAU*radii[0];
    const tex=idx=>{
      const ring=Math.floor(idx/sides),j=idx%sides;
      return [(j+(ring&1)*0.5)/sides,height[ring]/circumference];
    };
    const coords=Array.from({length:shell.pos.length/3},(_,i)=>tex(i));
    for(let t=0;t<shell.ids.length;t+=3){
      const a=shell.ids[t],b=shell.ids[t+1],c=shell.ids[t+2],ids=[a,b,c];
      const us=ids.map(i=>coords[i][0]);
      if(Math.max(...us)-Math.min(...us)>0.5)for(let k=0;k<3;k++)if(us[k]<0.5)us[k]++;
      for(let k=0;k<3;k++){indices.push(offset+ids[k]);uv.push(us[k]*2,coords[ids[k]][1]*2);}
    }
  }
  const wood=indices.length/3,base=positions.length/3;
  // Ground shoots grow about their individual soil anchors. Tree sprays belong to the crown.
  for(let i=0,j=0;i<d.length;i+=16){
    const dx=ground?d[i]*(heightMM-scale):0,dz=ground?d[i+2]*(heightMM-scale):0;
    const end=j+6*d[i+7];
    for(;j<end;j+=3){
      cardPoints[j]=cardPoints[j]*scale+dx;cardPoints[j+1]=Math.max(0,cardPoints[j+1])*scale;cardPoints[j+2]=cardPoints[j+2]*scale+dz;
      positions.push(cardPoints[j],cardPoints[j+1],cardPoints[j+2]);
    }
  }
  for(const j of cardIndices){indices.push(base+j);uv.push(cardUV[j*2],cardUV[j*2+1]);}
  for(let i=0;i<patchCards.length;i+=4){
    const at=positions.length/3;
    for(let k=i;k<i+4;k++){
      const [x,y,z]=patchCards[k];positions.push(x*heightMM,y*scale,z*heightMM);
    }
    for(const j of [0,1,2,0,2,3]){
      indices.push(at+j);
      const u=j===1||j===2?1:0;
      const x=i%8===0?u:1-u,y=j<2?1:0;
      if(stagedFoliage(p.form)){
        const stage=patchStages[i/4];uv.push(((stage&1)+x)*.5,((stage>>1)+y)*.5);
      }else uv.push(x,y);
    }
  }
  const triangleCount=indices.length/3;
  const preview=withPreview&&!patch?makePlantPreview(mesh.sleeves,cardPoints,cardUV,footprints,scale,wood):null;
  let radiusSquared=0;
  if(preview){
    const midHeight=heightMM*age*.5;
    for(let i=0;i<positions.length;i+=3){
      const x=positions[i],y=positions[i+1]-midHeight,z=positions[i+2];
      radiusSquared=Math.max(radiusSquared,x*x+y*y+z*z);
    }
  }
  return {vertices:Float32Array.from(positions),indices:Uint32Array.from(indices),uv:Float32Array.from(uv),nativeExact:true,preview,diameter:2*Math.sqrt(radiusSquared),
    vertexCount:positions.length/3,triangleCount,baseMaterial:wood?0:1,ranges:[{start:0,count:wood,material:0},{start:wood,count:triangleCount-wood,material:1}]};
}

async function encodePixels(bytes,width,height){
  const canvas=new OffscreenCanvas(width,height);
  canvas.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(bytes.buffer,bytes.byteOffset,bytes.byteLength),width,height),0,0);
  return new Uint8Array(await (await canvas.convertToBlob({type:'image/png'})).arrayBuffer());
}
let barkImages;
function bark(){
  if(barkImages)return barkImages;
  const size=192;
  const height=new Float32Array(size*size),color=new Uint8Array(height.length*4),normal=new Uint8Array(color.length);
  // Periodic, elongated noise describes discontinuous furrows; the gradient drives the matching relief.
  function grain(x,y,nx,ny,seed){
    const xx=x*nx,yy=y*ny,ix=Math.floor(xx),iy=Math.floor(yy),a=ease(0,1,xx-ix),b=ease(0,1,yy-iy);
    const at=(i,j)=>noise(seed,((ix+i)%nx+nx)%nx,((iy+j)%ny+ny)%ny);
    return lerp(lerp(at(0,0),at(1,0),a),lerp(at(0,1),at(1,1),a),b);
  }
  for(let y=0;y<size;y++)for(let x=0;x<size;x++){
    const u=x/size,v=y/size,w=u+0.039*grain(u,v,5,3,11)+0.012*grain(u,v,11,8,8);
    const furrow=Math.abs(2*grain(w,v,19,4,13)-1),fibre=grain(w,v,63,9,4),fine=grain(u,v,89,59,17);
    const h=.64*ease(.08,.48,furrow)+.23*fibre+.13*fine,i=y*size+x,o=4*i;
    height[i]=h;color[o]=69+32*h+2*fine;color[o+1]=58+29*h+2*fine;color[o+2]=49+23*h+2*fine;color[o+3]=255;
  }
  const at=(x,y)=>height[((y+size)%size)*size+(x+size)%size];
  for(let y=0;y<size;y++)for(let x=0;x<size;x++){
    const nx=.55*(at(x-1,y)-at(x+1,y)),ny=.55*(at(x,y-1)-at(x,y+1)),inv=1/Math.hypot(nx,ny,1),o=4*(y*size+x);
    normal[o]=Math.round((.5+.5*nx*inv)*255);normal[o+1]=Math.round((.5+.5*ny*inv)*255);normal[o+2]=Math.round((.5+.5*inv)*255);normal[o+3]=255;
  }
  barkImages=Promise.all([encodePixels(color,size,size),encodePixels(normal,size,size)]).catch(e=>{barkImages=null;throw e;});
  return barkImages;
}
  return {fields,presets,settings,makePlant,bark};
})();

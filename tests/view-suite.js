export const DIAGNOSTIC_PIXEL_LIMIT=64;
export function isOrthoWirePixel([r,g,b]){
 const luma=.2126*r+.7152*g+.0722*b,spread=Math.max(r,g,b)-Math.min(r,g,b);
 return luma>68&&luma<76&&spread>=28&&spread<=40;
}
export function physicalPixelNeighborhoods(screens,rect,backing){
 const stepX=rect.width/backing.width,stepY=rect.height/backing.height;
 return screens.flatMap(([x,y])=>[-1,0,1].flatMap(dy=>[-1,0,1].map(dx=>[x+dx*stepX,y+dy*stepY])));
}
export async function readDiagnosticPixels(call,points,options={}){
 const colors=[];
 for(let offset=0;offset<points.length;offset+=DIAGNOSTIC_PIXEL_LIMIT){
  const batch=points.slice(offset,offset+DIAGNOSTIC_PIXEL_LIMIT),result=await call('diagnostics.pixels',{...options,points:batch});
  if(!Array.isArray(result?.colors)||result.colors.length!==batch.length)throw Error('diagnostics.pixels returned an incomplete batch at '+offset);
  colors.push(...result.colors);
 }
 return {colors};
}
export async function runViewSuite(api){
 const results=[],call=(n,a={})=>api.call(n,a),inspect=()=>call('scene.inspect'),check=(name,pass,detail)=>{results.push({name,pass:!!pass,detail});if(!pass)throw Error(name);},clear=async()=>{const s=await inspect();if(s.objects.length)await call('scene.delete',{ids:s.objects.filter(n=>!n.parent).map(n=>n.hash)});};
 try{
  await clear();const modes=['wireframe','solid','solid-wire','isoparms'];for(let index=0;index<4;index++)await call('view.set',{index,shading:modes[index]});for(let index=0;index<4;index++){await call('view.set',{index});check('independent shading view '+index,(await inspect()).view.shading===modes[index]);}
  const saved=await call('scene.export',{includeData:true});await call('view.set',{index:0,shading:'solid-isoparms'});await call('scene.open',{name:'views.hash',base64:saved.base64});check('HASH preserves four view shading modes',(await inspect()).view.shadings.every((v,i)=>v===modes[i]));
  let sphere=await call('scene.create',{type:'sphere',params:{'angle approximation':30}});sphere=await call('scene.convert',{id:sphere.hash});check('To Editable preserves angle approximation',sphere.params['angle approximation']===undefined&&(await call('scene.inspect')).objects.find(n=>n.hash===sphere.sources[0]).params['angle approximation']===30);const before=sphere.mesh.triangles;const coarse=await call('scene.update',{id:sphere.sources[0],params:{'angle approximation':5}});check('patch angle approximation rebuilds surface',(await inspect()).objects.find(n=>n.hash===sphere.hash).mesh.triangles>before,{before,after:(await inspect()).objects.find(n=>n.hash===sphere.hash).mesh.triangles});await call('scene.update',{id:sphere.hash,name:'Share — сцена 🧪'});const share=await call('scene.share');const invalid=await call('scene.open',{url:'https://mozg4d.github.io/frame/#scene=v1.bm90LWd6aXA'}).then(()=>false,()=>true);check('invalid share payload leaves scene intact',invalid&&(await inspect()).objects.some(n=>n.hash===sphere.hash));check('share is packed HASH at requested host',share.url.startsWith('https://mozg4d.github.io/frame/#scene=v1.'));await clear();await call('scene.open',{url:share.url});check('AI opens a bug-report share URL without network fetch',(await inspect()).objects.some(n=>n.hash===sphere.hash&&n.name==='Share — сцена 🧪'&&(n.sources||[]).length===1));
  await clear();const mesh=await call('mesh.create',{vertices:[-100,-100,-120,100,-100,-120,0,100,80],indices:[0,1,2]});await call('view.set',{index:0,single:true,mode:'object',shading:'solid',camera:[0,0,1,0,0,0,0,0,0,0,3,.2]});const center=(await call('view.project',{point:[0,0,-20]})).screen,points=[[-12,-12],[0,-12],[12,-12],[-12,0],[0,0],[12,0],[-12,12],[0,12],[12,12]].map(p=>p.map((v,i)=>v+center[i]));await call('scene.select',{ids:[]});const solid=await call('diagnostics.pixels',{points});await call('view.set',{shading:'solid-wire'});const wire=await call('diagnostics.pixels',{points});check('near-plane clipped face stays shaded in Solid+Wire',solid.colors.every((p,i)=>p.slice(0,3).some(v=>Math.abs(v-24)>2)&&p.slice(0,3).every((v,k)=>Math.abs(v-wire.colors[i][k])<=1)),{solid:solid.colors,wire:wire.colors});
  await clear();const plane=await call('mesh.create',{vertices:[-50,-50,0,50,-50,0,-50,50,0,50,50,0],indices:[0,1,2,2,1,3]});await call('view.set',{index:2,shading:'solid',mode:'object',focus:plane.hash});await call('scene.select',{ids:[plane.hash]});const mid=(await call('view.project',{point:[-20,-10,0]})).screen,base=(await call('diagnostics.pixels',{points:[mid]})).colors[0];for(const mode of ['vertex','edge']){await call('view.set',{mode});const color=(await call('diagnostics.pixels',{points:[mid]})).colors[0];check('mode '+mode+' does not yellow-fill polygon owner',color.slice(0,3).every((v,i)=>Math.abs(v-base[i])<=1),{base,color});}
  await call('view.set',{shading:'wireframe'});await call('scene.select',{ids:[]});const line=(await call('view.project',{point:[0,-50,0]})).screen,dpr=Math.min(globalThis.devicePixelRatio||1,2),rows=Array.from({length:11},(_,i)=>[line[0],(Math.floor(line[1]*dpr)+i-5)/dpr]),pixels=(await call('diagnostics.pixels',{points:rows})).colors,materialLine=pixels.filter(isOrthoWirePixel).length;check('Orthographic part wire is one physical pixel',materialLine===1,pixels);
  await clear();const lit=await call('scene.create',{type:'sphere',params:{'angle approximation':5}});await call('view.set',{index:0,single:true,mode:'object',shading:'solid',camera:[.4,.65,1,0,0,0,0,0,0,0,0,3.2],focus:lit.hash});await call('scene.select',{ids:[]});const origin=(await call('view.project',{point:[0,0,0]})).screen,rim=(await call('view.project',{point:[50*Math.cos(.4),0,50*Math.sin(.4)]})).screen,radius=rim[0]-origin[0],shade=(await call('diagnostics.pixels',{points:[[origin[0],origin[1]-.6*radius],[origin[0],origin[1]+.6*radius]]})).colors;check('default studio sphere is brighter above and darker below',shade[0][0]>shade[1][0]*1.1&&shade[0][0]-shade[1][0]>8,shade);
  return {pass:true,results};
 }catch(e){results.push({name:'view regression suite',pass:false,error:e.stack});return {pass:false,results};}
}

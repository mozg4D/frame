import {validateProject,vector,SCHEMA} from './project.mjs';
import {canonicalCage} from './kernel.mjs';

const add=(a,b)=>a.map((v,k)=>v+b[k]),sub=(a,b)=>a.map((v,k)=>v-b[k]),mul=(a,n)=>a.map(v=>v*n);
const material=()=>({name:'Surface',color:[0.54,0.64,0.70],roughness:0.6,metallic:0});

export function newProject(name='Spline study'){
  return {schema:SCHEMA,name,units:'mm',components:[],references:[]};
}

// Small, explicitly authored cubic loft. Native Frame still owns surface
// recognition and tessellation; these are only sparse construction handles.
export function loftCage(K,rings,{angle=8,closed=true,capStart=false,capEnd=false,tension=1}={}){
  if(!Number.isFinite(angle)||angle<1||angle>180)throw Error('Loft angle must be in [1,180].');
  if(!Array.isArray(rings)||rings.length<2)throw Error('Loft needs at least two rings/rows.');
  const count=rings[0].length;
  if(count<(closed?3:2)||rings.some(r=>r.length!==count))throw Error('Loft rows need equal point counts.');
  for(const row of rings)for(const p of row)vector(p,'loft point');
  if(!Number.isFinite(tension)||tension<0)throw Error('Tension must be nonnegative.');
  const d=K.createSplineData({angle}),ids=rings.map(r=>r.map(p=>K.addSplineVertex(d,p.slice())));
  function tangent(points,i,cycle){
    if(cycle)return mul(sub(points[(i+1)%points.length],points[(i+points.length-1)%points.length]),tension/6);
    if(i===0)return mul(sub(points[1],points[0]),tension/3);
    if(i===points.length-1)return mul(sub(points[i],points[i-1]),tension/3);
    return mul(sub(points[i+1],points[i-1]),tension/6);
  }
  for(let r=0;r<rings.length;r++){
    const seq=K.addSplineSequence(d,closed);
    for(let i=0;i<count-(closed?0:1);i++){
      const j=(i+1)%count,id=K.addSplineSegment(d,seq,ids[r][i],ids[r][j],tangent(rings[r],i,closed),mul(tangent(rings[r],j,closed),-1));
      d.segments[id].soft=true;
      if(closed&&(r===0&&!capStart||r===rings.length-1&&!capEnd))d.segments[id].boundary=true;
    }
  }
  for(let i=0;i<count;i++){
    const points=rings.map(r=>r[i]),seq=K.addSplineSequence(d,false);
    for(let r=0;r<rings.length-1;r++){
      const id=K.addSplineSegment(d,seq,ids[r][i],ids[r+1][i],tangent(points,r,false),mul(tangent(points,r+1,false),-1));d.segments[id].soft=true;
    }
  }
  return {cage:d,rows:ids};
}

// Work on a private candidate. Failed edits never mutate the original project.
export function editProject(project,operations,K){
  validateProject(project,K);
  if(!Array.isArray(operations))throw Error('Edit file must contain an operations array.');
  const next=structuredClone(project),receipts=[];
  for(const op of operations){
    if(!op||typeof op.op!=='string')throw Error('An operation needs an op name.');
    let c=next.components.find(c=>c.id===op.component);
    if(['component.add','primitive','loft'].includes(op.op)){
      if(c||typeof op.component!=='string'||!op.component)throw Error('A new unique component ID is required.');
      c={id:op.component,name:op.name||op.component,material:{...material(),...op.material},cage:K.createSplineData({angle:op.angle??8})};
      if(op.surface!==undefined)c.surface=op.surface;next.components.push(c);
    }else if(!['reference.add','reference.remove','project.rename'].includes(op.op)&&!c)throw Error('Unknown component: '+op.component);
    const d=c?.cage;let result={};
    switch(op.op){
      case 'component.add':break;
      case 'component.remove':next.components=next.components.filter(x=>x!==c);break;
      case 'surface.set':if(typeof op.value!=='boolean')throw Error('surface.set value must be boolean.');c.surface=op.value;break;
      case 'primitive':{
        const defaults=K.modellerPrimitiveDefaults?.[op.type];
        if(!defaults)throw Error('Unsupported primitive; use cube, cylinder, tube, sphere, capsule, square, circle, polyhedron or helix.');
        const params={...defaults,...op.params};
        for(const [key,value]of Object.entries(params))if(typeof value!=='number'||!Number.isFinite(value)||value<=0)throw Error('Primitive '+key+' must be a positive finite number.');
        c.cage=canonicalCage(K.primitive(op.type,params));break;
      }
      case 'loft':{const r=loftCage(K,op.rings,op);c.cage=r.cage;result.rows=r.rows;break;}
      case 'vertex.add':result.vertex=K.addSplineVertex(d,vector(op.position).slice());break;
      case 'vertex.set':
        if(!d.vertices[op.vertex])throw Error('Unknown vertex: '+op.vertex);
        d.vertices[op.vertex]=vector(op.position).slice();break;
      case 'vertices.move':
        vector(op.delta);for(const id of op.vertices||[]){if(!d.vertices[id])throw Error('Unknown vertex: '+id);d.vertices[id]=add(d.vertices[id],op.delta);}break;
      case 'curve.add':{
        if(!d.vertices[op.a]||!d.vertices[op.b])throw Error('Curve endpoints must exist.');
        const seq=op.sequence||K.addSplineSequence(d,false);
        if(op.sequence&&!d.sequences.some(q=>q.id===seq))throw Error('Unknown sequence: '+seq);
        const id=K.addSplineSegment(d,seq,op.a,op.b,vector(op.ha||[0,0,0]),vector(op.hb||[0,0,0]));
        if(op.border)d.segments[id].boundary=true;if(op.soft!==undefined)d.segments[id].soft=!!op.soft;result.segment=id;break;
      }
      case 'handle.set':{
        const e=d.segments[op.segment];if(!e||!['ha','hb'].includes(op.side))throw Error('handle.set needs a segment and side ha/hb.');
        e[op.side]=vector(op.vector).slice();if(op.soft!==undefined)e.soft=!!op.soft;break;
      }
      case 'curve.split':
        if(!Number.isFinite(op.t)||op.t<=0||op.t>=1)throw Error('Split t must be strictly between zero and one.');
        result=K.splitSplineSegment(d,op.segment,op.t);break;
      case 'elements.delete':result=K.deleteSplineElements(d,{vertices:op.vertices||[],segments:op.segments||[]});break;
      case 'vertices.weld':
        if(!d.vertices[op.target]||!d.vertices[op.source])throw Error('Weld vertices must exist.');
        result.vertex=K.weldSplineVertices(d,op.target,op.source);break;
      case 'tangents.soft':
      case 'tangents.hard':K.setSplineSoft(d,op.vertices||[],op.op==='tangents.soft');break;
      case 'sequence.join':result=K.setSegmentsAsSequence(d,op.segments||[]);if(!result.ok)throw Error('Cannot join sequence: '+result.reason);break;
      case 'border.set':for(const id of op.segments||[]){if(!d.segments[id])throw Error('Unknown segment: '+id);d.segments[id].boundary=!!op.value;}break;
      case 'material.set':c.material={...c.material,...op.material};break;
      case 'approximation.set':
        if(!Number.isFinite(op.angle)||op.angle<1||op.angle>180)throw Error('Approximation angle must be in [1,180].');
        d.approximation={angle:op.angle};for(const e of Object.values(d.segments))e.approximation={angle:op.angle};break;
      case 'transform':{
        const translate=vector(op.translate||[0,0,0]),scale=vector(op.scale||[1,1,1]),origin=vector(op.origin||[0,0,0]);
        if(scale.some(v=>v===0))throw Error('Transform scale must be nonzero.');
        for(const [id,p] of Object.entries(d.vertices))d.vertices[id]=p.map((v,k)=>(v-origin[k])*scale[k]+origin[k]+translate[k]);
        for(const e of Object.values(d.segments))for(const side of ['ha','hb'])e[side]=e[side].map((v,k)=>v*scale[k]);
        for(const h of Object.values(d.freeHandles||{}))for(const side of ['in','out'])if(h[side])h[side]=h[side].map((v,k)=>v*scale[k]);break;
      }
      case 'boundary.match':{
        const source=next.components.find(x=>x.id===op.sourceComponent)?.cage;
        if(!source)throw Error('Unknown source component.');
        for(const pair of op.segments||[]){
          const target=d.segments[pair.target],s=source.segments[pair.source];if(!target||!s)throw Error('Boundary segment not found.');
          const [a,b,ha,hb]=pair.reverse?[s.b,s.a,s.hb,s.ha]:[s.a,s.b,s.ha,s.hb];
          d.vertices[target.a]=source.vertices[a].slice();d.vertices[target.b]=source.vertices[b].slice();target.ha=ha.slice();target.hb=hb.slice();
        }break;
      }
      case 'reference.add':{
        if(!op.reference?.path||!op.reference?.view)throw Error('Reference needs path and view.');
        next.references??=[];next.references=next.references.filter(r=>r.view!==op.reference.view);next.references.push(structuredClone(op.reference));break;
      }
      case 'reference.remove':next.references=(next.references||[]).filter(r=>r.view!==op.view);break;
      case 'project.rename':next.name=String(op.name);break;
      default:throw Error('Unknown operation: '+op.op);
    }
    receipts.push({op:op.op,component:op.component,...result});
  }
  validateProject(next,K);return {project:next,receipts};
}

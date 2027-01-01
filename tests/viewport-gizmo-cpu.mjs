import {isMainModule, runCPUSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import {readFile} from "node:fs/promises";
import assert from "node:assert/strict";
import {createHash} from "node:crypto";
import {extractBetween, extractStatement, replaceCode, extractFunction, hasCode, findCode, countCode, extractValue} from "./source-extract.mjs";
import vm from "node:vm";
import {loadActualBrowserFrameWasmCore} from "./wasm-browser-core.mjs";

// Numeric display
const {numericDisplayChecks} = await (async () => {
  globalThis.frameWasm = await loadActualBrowserFrameWasmCore();
  const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const section=(start,end)=>extractBetween(html,start,end);
const numbers=section('function numericExpressionValue(source){','const PAL =');
const numberAPI=Function(numbers+';return {compactNumberText,numericRoundoffTolerance,numericExpressionValue};')();
const bindSource=section('function bindNumber(input,o){',"FrameViewWindows.onDocument('pointerdown'");
const hudSource=extractStatement(html,"for(const [i,id]of ['px','rx','sx','py','ry','sy','pz','rz','sz'].entries()){$(id).ariaLabel=");
const units=[1e-6,1e-3,1,10,100,1000,1e6];
function binding(initial,options={},unit=2,source=bindSource,FrameWasmCore=globalThis.frameWasm){
 let value=initial,sets=0,commits=0,restores=0;
 const events=new Map(),captures=new Set(),document={activeElement:null,body:{classList:{remove(){},add(){}}}};
 const input={value:'',placeholder:'',dataset:{},style:{},closest:()=>null,addEventListener:(name,fn)=>events.set(name,fn),setPointerCapture:id=>captures.add(id),hasPointerCapture:id=>captures.has(id),releasePointerCapture:id=>captures.delete(id),select(){}};
 const fire=(name,event={})=>events.get(name)?.({preventDefault(){},stopPropagation(){},...event});
 input.focus=()=>{if(document.activeElement===input)return;document.activeElement?.blur();document.activeElement=input;fire('focus');};input.blur=()=>{if(document.activeElement!==input)return;document.activeElement=null;fire('blur');};
 const runtime=Function('document','snapshot','restore','checkpoint','unitMillimeters','displayUnitIndex','getSelection','FrameWasmCore',numbers+";let numericSession=null,framePointerLock=null,numericDragInput=null;const FrameDock={invalidate(){}},frameUnlockPointer=()=>{},frameEdgePointer=()=>{},resumeAttributesAfterNumber=()=>{};"+source+';return {bindNumber,finish:accept=>numericSession?.finish(accept),session:()=>numericSession?.input};');
 const o={get:()=>value,set:v=>{value=v;sets++;},...options};
 const model=runtime(document,()=>value,v=>{value=v;restores++;},v=>{if(v!==value)commits++;},units,unit,()=>null,FrameWasmCore);model.bindNumber(input,o);
 return {input,fire,finish:model.finish,session:model.session,captures,value:()=>value,counts:()=>({sets,commits,restores}),type:text=>{input.value=text;fire('input');},state:()=>document};
}
function hud(state,unit=2){
 const fields={};Function('window','bindNumber','$','current','selected','node','unitMillimeters','displayUnitIndex','numericRoundoffTolerance',hudSource)({frameEngine:{transformState:state}},(input,o)=>fields[input.id]=o,id=>({id}),()=>null,[],()=>null,units,unit,numberAPI.numericRoundoffTolerance);return fields;
}
async function numericDisplayChecks(){
 const {loadActualBrowserFrameWasmCore}=await import('./wasm-browser-core.mjs');
 const core=await loadActualBrowserFrameWasmCore();
 const bind=(initial,options={},unit=2,source=bindSource)=>binding(initial,options,unit,source,core);
 const checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 const {compactNumberText:format,numericRoundoffTolerance:tolerance,numericExpressionValue:parse}=numberAPI;
 try{
  check('Computed Float64 residue has an explicit scale-relative display tolerance',()=>{
   const values=[1000,1.7e-13,1500],eps=tolerance(values);assert.equal(eps,1500*Number.EPSILON*16);assert.equal(format(values[1],8,eps),'0');assert.equal(format(-values[1],8,eps),'0');assert.notEqual(format(eps*1.01,8,eps),'0');assert.equal(tolerance([0,-0]),0);assert.equal(tolerance([NaN,Infinity,-Infinity]),0);
  });
  check('Authored scalar numbers retain scientific notation at every magnitude',()=>{
   for(const v of [1e-4,1e-6,1e-9,1e-12,1e-16,1e-30,Number.MIN_VALUE])for(const sign of [1,-1]){assert.notEqual(format(v*sign),'0');assert.equal(Math.sign(Number(format(v*sign))),sign);}
   assert.equal(format(0),'0');assert.equal(format(-0),'0');assert.equal(format(NaN),'');assert.equal(format(Infinity),'');assert.equal(format(-Infinity),'');
  });
  check('Tiny standalone dimensions are not compared with a fixed millimeter epsilon',()=>{
   for(const scale of [1e-18,1e-12,1e-6,1,1e6,1e12]){const state={position:[0,0,0],size:[scale,scale*2,scale/10],rotation:[0,0,0]},fields=hud(state);for(const id of ['sx','sy','sz'])assert.notEqual(format(fields[id].get(),8,fields[id].zeroTolerance()),'0');}
  });
  check('Computed zero policy applies to position, angle and dimensions in all display units',()=>{
   for(let unit=0;unit<units.length;unit++){
    const state={position:[2e-14,-2e-14,0],size:[1200,2e-13,1400],rotation:[2e-14,-2e-14,90]},fields=hud(state,unit);
    for(const id of ['px','py','sy','rx','ry'])assert.equal(format(fields[id].get(),8,fields[id].zeroTolerance()),'0',id+' '+unit);
    assert.equal(Number(format(fields.sx.get(),8,fields.sx.zeroTolerance())),1200/units[unit]);assert.equal(format(fields.rz.get(),8,fields.rz.zeroTolerance()),'90');
   }
  });
  check('Meaningful thin dimensions and angles survive beside ordinary dimensions',()=>{
   const fields=hud({position:[.001,-.002,0],size:[1000,1e-6,1500],rotation:[1e-8,-1e-8,90]});for(const id of ['px','py','sy','rx','ry'])assert.notEqual(format(fields[id].get(),8,fields[id].zeroTolerance()),'0');
  });
  check('Shared formatter retains integer, explicit precision and expression rules',()=>{
   const integer=binding(1.6,{int:true});assert.equal(integer.input.value,'2');const fixed=binding(-.0001,{prec:3});assert.equal(fixed.input.value,'0');fixed.input.focus();fixed.input.blur();assert.equal(fixed.value(),-.0001);assert.equal(fixed.counts().sets,0);
   assert.equal(parse('1e-16'),1e-16);assert.equal(parse('0.1+0.2-0.3'),5.551115123125783e-17);assert.equal(parse('sqrt(4)'),2);assert.equal(parse('garbage'),null);
  });
  for(const deferred of [false,true])check('Untouched focus/blur/Enter preserve exact '+(deferred?'deferred transform':'live scalar')+' values',()=>{
   for(const value of [2e-13,-2e-13,1.234567891234567,1e-12]){const x=binding(value,{deferText:deferred,zeroTolerance:()=>1e-12});for(let i=0;i<3;i++){x.input.focus();x.fire('keydown',{key:i%2?'Enter':'Escape'});if(i%2===0)x.input.blur();}assert.equal(x.value(),value);assert.equal(x.counts().sets,0);assert.equal(x.counts().commits,0);}
  });
  check('Typing zero is an explicit edit even when displayed text was already zero',()=>{
   const x=binding(2e-13,{deferText:true,zeroTolerance:()=>1e-12});assert.equal(x.input.value,'0');x.input.focus();x.type('0');assert.equal(x.value(),2e-13);x.fire('keydown',{key:'Enter'});assert.equal(x.value(),0);assert.equal(x.counts().commits,1);
  });
  check('Typing a meaningful tiny quantity stores it exactly, and Escape cancels it',()=>{
   for(const deferred of [false,true]){const x=binding(12,{deferText:deferred});x.input.focus();x.type('1e-16');x.fire('keydown',{key:'Enter'});assert.equal(x.value(),1e-16);assert.equal(x.input.value,'1e-16');x.input.focus();x.type('5e-15');x.fire('keydown',{key:'Escape'});assert.equal(x.value(),1e-16);}
  });
  check('Invalid, empty and repeated editing cannot commit display-only zero',()=>{
   for(const text of ['','bad','1/0']){const x=binding(2e-13,{zeroTolerance:()=>1e-12});x.input.focus();x.type(text);x.input.blur();assert.equal(x.value(),2e-13);assert.equal(x.counts().sets,0);assert.equal(x.counts().commits,0);}
  });
  check('Arrow keys step the underlying value rather than its rounded display',()=>{
   const x=binding(1.234567891234567);x.input.focus();x.fire('keydown',{key:'ArrowUp'});const exact=1.234567891234567+1;assert.equal(x.value(),exact);x.input.blur();assert.equal(x.value(),exact);assert.equal(x.counts().sets,1);
   const residue=binding(2e-13,{zeroTolerance:()=>1e-12,keyStep:1e-13});residue.input.focus();residue.fire('keydown',{key:'ArrowUp'});assert.equal(residue.value(),3.0000000000000003e-13);residue.input.blur();assert.equal(residue.counts().sets,1);
  });
  check('Arrow and wheel keep distinct steps at large magnitudes and preserve display units',()=>{
   const x=bind(1000);x.input.focus();x.fire('keydown',{key:'ArrowUp'});assert.equal(x.value(),1001);
   x.fire('keydown',{key:'Escape'});assert.equal(x.value(),1000);
   x.input._stepWheel({deltaY:-1,shiftKey:true});assert.equal(x.value(),1100);
   const n=bind(1000,{int:true});n.input.focus();n.fire('keydown',{key:'ArrowUp',altKey:true});assert.equal(n.value(),1001);
   const cm=bind(1000,{length:true},3);cm.input.focus();cm.fire('keydown',{key:'ArrowUp'});assert.equal(cm.value(),1010);
   cm.fire('keydown',{key:'ArrowDown',altKey:true});assert.equal(cm.value(),1009);
  });
  check('Arrow keys resolve a newly typed expression before stepping',()=>{
   const x=binding(0,{deferText:true});x.input.focus();x.type('2+3');x.fire('keydown',{key:'ArrowDown'});assert.equal(x.value(),4);x.input.blur();assert.equal(x.value(),4);
  });
  check('A scrub click without motion does not quantize the displayed value',()=>{
   for(const focused of [false,true]){const x=binding(2e-13,{zeroTolerance:()=>1e-12});if(focused)x.input.focus();x.input._scrubStart({pointerId:1,clientX:0,clientY:0});x.input._scrubEnd({pointerId:1});assert.equal(x.value(),2e-13);assert.equal(x.counts().sets,0);}
  });
  check('Scrubbing commits an explicit deferred edit before movement',()=>{
   const x=bind(2e-13,{deferText:true,zeroTolerance:()=>1e-12});x.input.focus();x.type('4');x.input._scrubStart({pointerId:1,clientX:0,clientY:0});x.input._scrubMove({pointerId:1,clientX:12,clientY:0,preventDefault(){}});x.input._scrubEnd({pointerId:1});assert.equal(x.value(),4.2);assert.equal(x.counts().commits,1);
  });
  check('Wheel stepping, normal precision and range clamps retain native behavior',()=>{
   const x=binding(5,{prec:1,min:0,max:6,stepFixed:.1});x.input._stepWheel({deltaY:-1});assert.equal(x.value(),5.1);x.input.focus();x.type('999');x.input.blur();assert.equal(x.value(),6);x.input.focus();x.type('-1');x.input.blur();assert.equal(x.value(),0);
  });
  check('Unit-converted parameter typing and untouched focus preserve canonical values',()=>{
   for(let u=0;u<units.length;u++){const x=binding(1.2345678912345e-9,{length:true},u);x.input.focus();x.input.blur();assert.equal(x.value(),1.2345678912345e-9);assert.equal(x.counts().sets,0);x.input.focus();x.type('0.5');x.input.blur();assert.equal(x.value(),.5*units[u]);}
  });
  check('Boundary, precision and parser rules retain finite canonical numbers',()=>{
   const eps=tolerance([1200,2400]);for(const sign of [-1,1]){assert.equal(format(sign*eps,8,eps),'0');assert.notEqual(format(sign*eps*1.01,8,eps),'0');}
   assert.equal(format(-0,8,0),'0');assert.equal(format(123456789),'1.2345679e+8');assert.equal(format(.0000123456789),'1.2345679e-5');
   for(const [text,value]of [['−0',-0],['0,125',.125],['０００１２',12],['2*(3+4)',14],['1e-16',1e-16]])assert.equal(parse(text),value,text);
   for(const text of ['NaN','Infinity','1/0','2+','sqrt(-1)'])assert.equal(parse(text),null,text);
  });
  check('Modifier arrows, repeated keys, integer and range rules preserve exact base',()=>{
   const initial=1.234567891234567,x=binding(initial);x.input.focus();x.fire('keydown',{key:'ArrowUp',shiftKey:true});x.fire('keydown',{key:'ArrowDown',altKey:true});x.fire('keydown',{key:'ArrowUp',repeat:true});x.input.blur();assert.equal(x.value(),initial+10-.1+1);assert.equal(x.counts().sets,3);assert.equal(x.counts().commits,1);
   const integer=binding(2,{int:true,min:0,max:3});integer.input.focus();integer.fire('keydown',{key:'ArrowUp',altKey:true});integer.fire('keydown',{key:'ArrowUp',shiftKey:true});integer.input.blur();assert.equal(integer.value(),3);assert.equal(integer.counts().commits,1);
  });
  check('Keyboard event prevention and propagation are retained without rewriting on navigation',()=>{
   const x=binding(1.234567891234567);let stopped=0,prevented=0;const event=key=>({key,stopPropagation(){stopped++;},preventDefault(){prevented++;}});x.input.focus();for(const key of ['Tab','ArrowLeft','Home','a'])x.fire('keydown',event(key));assert.equal(stopped,4);assert.equal(prevented,0);assert.equal(x.counts().sets,0);x.fire('keydown',event('ArrowUp'));x.fire('keydown',event('Enter'));assert.equal(stopped,6);assert.equal(prevented,2);assert.equal(x.session(),undefined);
  });
  check('Repeated edits after arrows, wheel and cancellation begin fresh transactions',()=>{
   const x=binding(1.234567891234567,{deferText:true});x.input.focus();x.type('2+3');x.fire('keydown',{key:'ArrowUp'});x.type('7e-9');x.fire('keydown',{key:'Enter'});assert.equal(x.value(),7e-9);assert.equal(x.counts().commits,1);
   x.input.focus();x.type('12');x.input._stepWheel({deltaY:-1});assert.equal(x.value(),1.007e-6);const wheel=x.value();x.type('8e-10');x.fire('keydown',{key:'Escape'});assert.equal(x.value(),wheel);assert.equal(x.counts().commits,2);assert.equal(x.session(),undefined);
   x.input.focus();x.type('3e-11');x.input.blur();assert.equal(x.value(),3e-11);assert.equal(x.counts().commits,3);
  });
  check('Focused wheel and continued arrows never reapply a rounded display',()=>{
   const initial=1.234567891234567,x=binding(initial);x.input.focus();x.input._stepWheel({deltaY:-1});assert.equal(x.value(),initial+.1);x.fire('keydown',{key:'ArrowUp'});x.input.blur();assert.equal(x.value(),initial+.1+1);assert.equal(x.counts().sets,2);assert.equal(x.counts().commits,2);
  });
  check('Scrub click, threshold and mismatched pointer leave precise values unchanged',()=>{
   const initial=1.234567891234567,x=binding(initial);x.input.focus();x.input._scrubStart({pointerId:3,clientX:100,clientY:100});x.input._scrubMove({pointerId:9,clientX:200,clientY:100,preventDefault(){}});assert.equal(x.input._scrubEnd({pointerId:9}),false);assert.equal(x.captures.has(3),true);x.input._scrubMove({pointerId:3,clientX:101,clientY:100,preventDefault(){}});assert.equal(x.input._scrubEnd({pointerId:3}),false);assert.equal(x.value(),initial);assert.equal(x.counts().sets,0);assert.equal(x.captures.size,0);x.input.blur();assert.equal(x.counts().sets,0);
  });
  check('Untouched scrub starts from precise data and preserves Float64 without 12-digit rounding',()=>{
   const initial=1.234567891234567,expected=initial+.2,x=bind(initial);x.input.focus();x.input._scrubStart({pointerId:4,clientX:100,clientY:100});assert.equal(x.counts().sets,0);x.input._scrubMove({pointerId:4,clientX:112,clientY:100,preventDefault(){}});x.input._scrubEnd({pointerId:4});const after=x.value();assert(Math.abs(after-expected)<=4e-16&&after!==1.43456789123);assert.equal(x.counts().sets,1);assert.equal(x.counts().commits,1);assert.equal(x.captures.size,0);x.input.focus();x.input.blur();assert.equal(x.value(),after);assert.equal(x.counts().sets,1);
  });
  check('Segmented 1px scrub equals single move and hidden compact steps show exact text until changed',()=>{
   const a=bind(0,{stepFixed:.1}),b=bind(0,{stepFixed:.1});
   a.input._scrubStart({pointerId:1,clientX:100,clientY:100});a.input._scrubMove({pointerId:1,clientX:106,clientY:100,preventDefault(){}});a.input._scrubEnd({pointerId:1});
   b.input._scrubStart({pointerId:2,clientX:100,clientY:100});for(let i=1;i<=6;i++)b.input._scrubMove({pointerId:2,clientX:100+i,clientY:100,preventDefault(){}});b.input._scrubEnd({pointerId:2});
   assert.equal(a.value(),0.1);assert.equal(b.value(),a.value());
   const big=bind(2275800000000,{stepFixed:1});
   assert.equal(big.input.value,'2.2758e+12');
   big.input._scrubStart({pointerId:3,clientX:100,clientY:100});big.input._scrubMove({pointerId:3,clientX:202,clientY:100,preventDefault(){}});big.input._scrubEnd({pointerId:3});
   assert.equal(big.value(),2275800000017);assert.equal(big.input.value,'2275800000017');
   big.input.focus();big.input.blur();assert.equal(big.value(),2275800000017);assert.equal(big.input.value,'2275800000017');
   big.input.focus();big.type('2275800000017');big.input.blur();assert.equal(big.input.value,'2.2758e+12');
  });
  check('Interrupted scrub completion is idempotent and permits a new edit',()=>{
   const x=bind(5,{stepFixed:.1});x.input.focus();x.input._scrubStart({pointerId:5,clientX:0,clientY:0});x.input._scrubMove({pointerId:5,clientX:12,clientY:0,preventDefault(){}});assert.equal(x.input._scrubEnd({}),true);assert.equal(x.input._scrubEnd({pointerId:5}),false);assert.equal(x.counts().commits,1);assert.equal(x.session(),undefined);assert.equal(x.captures.size,0);x.input.focus();x.type('6');x.fire('keydown',{key:'Enter'});assert.equal(x.value(),6);assert.equal(x.counts().commits,2);
  });
  check('Custom snapshot, update, finish, commit and revert callbacks keep lifecycle order',()=>{
   const calls=[];let x;const opts={deferText:true,snap:()=>{calls.push('snap');return x.value();},update:()=>calls.push('update'),finish:()=>calls.push('finish'),commit:before=>calls.push(['commit',before]),revert:before=>calls.push(['revert',before])};x=binding(1.234567891234567,opts);x.input.focus();x.input.focus();x.input.blur();assert.deepEqual(calls,['snap','finish',['commit',1.234567891234567]]);assert.equal(x.counts().sets,0);
   calls.length=0;x.input.focus();x.type('7');x.fire('keydown',{key:'Enter'});assert.deepEqual(calls,['snap','update','finish',['commit',1.234567891234567]]);calls.length=0;x.input.focus();x.type('8');x.fire('keydown',{key:'Escape'});assert.deepEqual(calls,['snap',['revert',7]]);assert.equal(x.value(),7);assert.equal(x.session(),undefined);
  });
  check('Session interruption commits once and resets text intent for subsequent focus',()=>{
   const calls=[],x=binding(1.234567891234567,{finish:()=>calls.push('finish')});x.input.focus();x.type('2.345678912345678');x.finish(true);x.finish(true);x.input.blur();assert.equal(x.value(),2.345678912345678);assert.equal(x.counts().commits,1);assert.deepEqual(calls,['finish']);x.input.focus();x.fire('keydown',{key:'Enter'});assert.equal(x.counts().sets,1);assert.equal(x.value(),2.345678912345678);
  });
  check('Reentrant update blur cannot prematurely finish or round an active input write',()=>{
   let x;x=binding(0,{update:()=>x.input.blur()});x.input.focus();x.type('1.234567891234567');assert.equal(x.value(),1.234567891234567);assert.equal(x.counts().commits,0);x.finish(true);assert.equal(x.counts().commits,1);assert.equal(x.counts().sets,1);
  });
  check('Historical arrow and focused scrub start would quantize the precise source',()=>{
   const arrow=replaceCode(bindSource,'const parsed=textEdited?numericExpressionValue(input.value):null','const parsed=numericExpressionValue(input.value)');const x=binding(1.234567891234567,{},2,arrow);x.input.focus();x.fire('keydown',{key:'ArrowUp'});assert.notEqual(x.value(),1.234567891234567+1);
   const scrub=replaceCode(bindSource,'document.activeElement===input&&textEdited&&parsed!==null','document.activeElement===input&&parsed!==null');const y=binding(2e-13,{zeroTolerance:()=>1e-12},2,scrub);y.input.focus();y.input._scrubStart({pointerId:1,clientX:0,clientY:0});assert.equal(y.value(),0);
  });
  check('Historical blur behavior would corrupt an untouched display-only zero',()=>{
   const old=replaceCode(bindSource,'if(textEdited&&parsed!==null)apply(parsed);','if(parsed!==null)apply(parsed);');const x=binding(2e-13,{zeroTolerance:()=>1e-12},2,old);x.input.focus();x.input.blur();assert.equal(x.value(),0);assert.equal(x.counts().commits,1);
  });
  const start=performance.now();let total=0;for(let i=0;i<100000;i++){const values=[1200,(i%2?1:-1)*2e-13,1400],eps=tolerance(values);for(const v of values)total+=format(v,8,eps).length;}const ms=performance.now()-start;check('100000 completed three-axis formatting updates stay below 1 second',()=>{assert(ms<1000);assert.equal(total,900000);});timings.push({name:'100000 complete three-axis format updates',ms,budgetMs:1000});
  const edit=binding(1.234567891234567),editStart=performance.now();for(let i=0;i<10000;i++){edit.input.focus();edit.fire('keydown',{key:'ArrowUp'});edit.input.blur();}const editMs=performance.now()-editStart;check('10000 completed numeric edit sessions stay below 1 second',()=>{assert(editMs<1000);assert.equal(edit.counts().commits,10000);assert.equal(edit.counts().sets,10000);});timings.push({name:'10000 completed synthetic numeric edit sessions',ms:editMs,budgetMs:1000});
  return {pass:true,checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex'),scope:'CPU shipped numeric formatter and numeric event handlers; native browser/GPU checks are separate.'};
 }catch(error){return {pass:false,checks,timings,error:error.stack,indexSHA256:createHash('sha256').update(html).digest('hex')};}
}
  return {numericDisplayChecks};
})();
export {numericDisplayChecks};

// Pointer return
export function pointerReturnChecks(source){
 const block=extractBetween(source,'let framePointerLock=null,framePointerLockBlocked=false','function bindNumber(input,o){'),checks=[],timings=[],check=(name,pass)=>{assert.ok(pass,name);checks.push({name,pass:true});};
 function setup({id='frame-engine-canvas',left=0,top=0,width=1600,height=900,dpr=1,nativeX=1498,nativeY=300,screenX=left+1598,screenY=top+400}={}){
  const handlers=new Map(),windowHandlers=new Map(),events=[],screen={availLeft:left,availTop:top,availWidth:width,availHeight:height};let requests=0,exits=0,held=true;
  const document={defaultView:{screen,innerWidth:width,innerHeight:height,devicePixelRatio:dpr},pointerLockElement:null,hidden:false,exitPointerLock(){exits++;this.pointerLockElement=null;}};
  const element={id,ownerDocument:document,dispatchEvent(e){events.push(e);},setPointerCapture(){held=true;},hasPointerCapture(){return held;},releasePointerCapture(){held=false;},requestPointerLock(options){assert.equal(options,undefined,'Platform acceleration is retained');requests++;document.pointerLockElement=element;}};
  const scope={document,PointerEvent:class{constructor(type,init){Object.assign(this,{type,isTrusted:false},init);}},FrameViewWindows:{inputDocument:document,onDocument(type,fn){const h=handlers.get(type)||[];h.push(fn);handlers.set(type,h);},onWindow(type,fn){windowHandlers.set(type,fn);}}};vm.createContext(scope);vm.runInContext(block,scope);
  const base={isTrusted:true,pointerId:7,buttons:1,clientX:nativeX,clientY:nativeY,screenX,screenY};
  const fire=(type,extra={})=>{const e={type,currentTarget:document,timeStamp:1,movementX:0,movementY:0,stopImmediatePropagation(){this.stopped=true;},preventDefault(){},...base,...extra};for(const h of handlers.get(type)||[])h(e);return e;};
  const edge=extra=>{scope.e={...base,...extra};scope.el=element;vm.runInContext('frameEdgePointer(e,el)',scope);};
  const locked=()=>{edge();fire('pointerlockchange');};
  const move=(x,y)=>fire('mousemove',{movementX:x,movementY:y,isTrusted:false});
  const sample=(list,stamp=2,mouseStamp=stamp)=>{fire('pointermove',{timeStamp:stamp,getCoalescedEvents:()=>list.map(([movementX,movementY])=>({movementX,movementY}))});fire('mousemove',{timeStamp:mouseStamp,movementX:list.reduce((n,p)=>n+p[0],0),movementY:list.reduce((n,p)=>n+p[1],0)});};
  return {scope,element,document,events,fire,edge,locked,move,sample,get:()=>vm.runInContext('framePointerLock',scope),count:()=>({requests,exits}),windowHandlers};
 }
 for(const offset of [[0,0],[-1600,-200]]){
  const s=setup({left:offset[0],top:offset[1]});
  for(const p of [[offset[0]+10,offset[1]+10],[offset[0]+800,offset[1]+450],[offset[0]+1590,offset[1]+890]])s.edge({screenX:p[0],screenY:p[1]});
  check('No lock request before the screen edge '+offset,s.count().requests===0&&s.get()===null);
  s.edge({buttons:0});check('Hover cannot acquire lock '+offset,s.count().requests===0);
  s.edge({isTrusted:false});check('Synthetic movement cannot acquire lock '+offset,s.count().requests===0);
  s.locked();check('Edge acquires one native lock '+offset,s.count().requests===1&&s.document.pointerLockElement===s.element);
  for(let i=0;i<5;i++){s.move(40,-20);s.move(-65,20);s.move(25,0);}
  check('Repeated virtual screen re-entry retains lock '+offset,s.document.pointerLockElement===s.element&&s.count().exits===0&&s.count().requests===1);
  check('All relative movement remains continuous '+offset,s.get().x===1498&&s.get().y===300&&s.events.length===15);
  s.edge();check('A held lock never requests another lock '+offset,s.count().requests===1);
  s.fire('pointerup',{button:0,buttons:0});check('Release finishes once, with no displacement '+offset,s.get()===null&&!s.document.pointerLockElement&&s.count().exits===1&&s.events.at(-1).type==='pointerup'&&s.events.at(-1).clientX===1498);
  s.fire('mouseup',{buttons:0});s.fire('pointerlockchange');check('Late release/lock notifications do not duplicate the end '+offset,s.events.filter(e=>e.type==='pointerup').length===1&&!s.events.some(e=>e.type==='pointercancel'));
 }
 for(const type of ['pointerup','mouseup','pointercancel'])for(const pending of [false,true]){
  const s=setup();if(pending)s.element.requestPointerLock=()=>undefined;s.edge();if(!pending){s.fire('pointerlockchange');s.move(-80,10);}s.fire(type,{buttons:0});
  check('End is delivered once '+type+' pending='+pending,s.get()===null&&s.events.filter(e=>e.type===(type==='pointercancel'?'pointercancel':'pointerup')).length===1&&!s.document.pointerLockElement);
  if(pending){s.document.pointerLockElement=s.element;s.fire('pointerlockchange');check('Late acquisition after '+type+' is released',!s.document.pointerLockElement);}
 }
 for(const pending of [false,true])for(const cancel of ['Escape','blur','hidden']){
  const s=setup();if(pending)s.element.requestPointerLock=()=>undefined;s.edge();if(!pending)s.fire('pointerlockchange');
  if(cancel==='Escape')s.fire('keydown',{key:'Escape'});else if(cancel==='blur')s.windowHandlers.get('blur')();else{s.document.hidden=true;s.fire('visibilitychange');}
  check('Cancellation clears '+cancel+' pending='+pending,s.get()===null&&!s.document.pointerLockElement&&!s.element.hasPointerCapture()&&s.events.filter(e=>e.type==='pointercancel').length===1);
 }
 {
  const s=setup({id:'inpRough'});s.locked();s.move(40,0);s.move(-80,0);check('Numeric scrub retains unlimited native lock',s.document.pointerLockElement===s.element&&s.get().x===1458);s.fire('pointerup',{buttons:0});check('Numeric release clears lock',s.get()===null);
 }
 {
  const s=setup();s.locked();s.document.pointerLockElement=null;s.fire('pointerlockchange');s.fire('pointerlockchange');check('Unexpected native lock loss cancels once',s.get()===null&&s.events.filter(e=>e.type==='pointercancel').length===1);
 }
 {
  const s=setup();s.fire('pointerdown');s.edge({buttons:2});s.fire('pointerlockchange');s.move(-80,0);s.fire('pointerup',{buttons:0,button:2});check('Right-drag release suppresses context menu outside the canvas',s.fire('contextmenu').stopped);s.fire('pointerdown');check('Next independent context click remains available',!s.fire('contextmenu').stopped);
 }
 {
  const s=setup();s.locked();const other={defaultView:{screen:{}},hidden:false};check('Another document cannot supply movement',!s.fire('pointermove',{currentTarget:other,clientX:12}).stopped&&s.get().x===1498);s.fire('mousemove',{currentTarget:other,movementX:40});check('Another document mouse movement is ignored',s.get().x===1498);other.hidden=true;s.fire('visibilitychange',{currentTarget:other});s.fire('pointerlockchange',{currentTarget:other});check('Other document transitions cannot cancel the gesture',!!s.get());
 }
 {
  const s=setup();s.element.requestPointerLock=()=>{throw Error('Denied');};s.edge();check('Denied request leaves ordinary capture intact',s.get()===null&&s.element.hasPointerCapture());s.element.requestPointerLock=()=>{throw Error('Must not retry');};s.edge();check('Denied request stays blocked during this gesture',s.get()===null);s.fire('pointerdown');s.element.requestPointerLock=()=>{s.document.pointerLockElement=s.element;};s.locked();check('Next gesture can acquire after a denial',!!s.get());
 }
 {
  const s=setup();s.element.requestPointerLock=()=>undefined;s.edge();s.fire('pointermove',{clientX:1490,clientY:305});check('Pending acquisition preserves actual movement',s.get().x===1490&&s.get().y===305&&s.events.at(-1).clientX===1490);s.fire('pointerlockerror');check('Legacy rejection clears only the pending request',s.get()===null);
 }
 for(const dpr of [1,2]){
  const s=setup({dpr});s.locked();s.sample([[0,0]]);s.sample([[-698*dpr,150*dpr]],3);check('Zero sample does not consume the initial recenter guard DPR'+dpr,s.get().x===1498&&s.get().y===300);s.sample([[8,-4]],4);check('Following actual movement is preserved DPR'+dpr,s.get().x===1506&&s.get().y===296);
 }
 {
  const s=setup();s.locked();s.sample([[8,-4]]);check('First ordinary movement is not discarded',s.get().x===1506&&s.get().y===296);s.sample([[-698,150]],3);check('Later large motion is not filtered as an initial warp',s.get().x===808&&s.get().y===446);
 }
 {
  const s=setup();s.edge();
  s.sample([[8,-4],[-699,155],[11,2]],2,2.4);
  check('A delayed lock notification and motion on both sides of the warp preserve the virtual cursor',s.get().x===1516&&s.get().y===303);
  s.fire('pointerlockchange');s.sample([[-698,150]],3);
  check('A delayed lock notification does not re-arm the warp filter',s.get().x===818&&s.get().y===453);
 }
 for(const dpr of [1,2]){
  const s=setup({width:984,height:665,nativeX:435,nativeY:1572,screenX:1043,screenY:2159,dpr});s.locked();
  // Physical Windows trace: first DOM sample already combines center warp and motion.
  const warp=[57*dpr,-1240*dpr],real=[-17,69];s.sample([[warp[0]+real[0],warp[1]+real[1]],[-15,70],[0,0],[-17,70]]);
  check('Mixed initial warp retains residual and later coalesced motion DPR'+dpr,s.get().x===435-49&&s.get().y===1572+209&&s.document.pointerLockElement===s.element);
 }
 {
  const s=setup({width:984,height:665,nativeX:306,nativeY:1572,screenX:914,screenY:2159});s.locked();s.fire('mousemove',{movementX:175,movementY:-1207});check('Physical aggregate trace subtracts the center displacement without unlock',s.get().x===295&&s.get().y===1605&&s.count().exits===0);
 }
 {
  const s=setup({width:984,height:665,nativeX:135,nativeY:1572,screenX:743,screenY:2159});s.locked();s.sample([[354,-1206],[-3,26]]);check('Verified held-gesture physical trace preserves both real samples',s.get().x===129&&s.get().y===1632&&s.count().exits===0);s.sample([[-11,83]],3);check('Following physical trace motion is unchanged',s.get().x===118&&s.get().y===1715);
 }
 for(const dpr of [1,1.1,1.25,1.5,2])for(const [nativeX,nativeY] of [[-600,300],[1498,300],[700,-500],[700,1200]]){
  const s=setup({dpr,nativeX,nativeY});s.locked();const wx=(800-nativeX)*dpr,wy=(450-nativeY)*dpr;s.sample([[0,0],[wx,wy],[8,-4]]);
  check('Closest native scale removes only center warp '+dpr+' '+nativeX+','+nativeY,s.get().x===nativeX+8&&s.get().y===nativeY-4);
 }
 check('No fake DOM cursor or raw-input substitution',!block.includes('createElementNS')&&!block.includes('frame-navigation-cursor')&&!block.includes('unadjustedMovement'));
 const s=setup(),begin=performance.now();for(let i=0;i<10000;i++){s.fire('pointerdown');s.locked();s.move(40,0);s.move(-60,0);s.fire('pointerup',{buttons:0});}const ms=performance.now()-begin;check('10000 completed held-edge cycles stay below 2 seconds',ms<2000);timings.push({name:'10000 complete held-edge cycles',ms,limit:2000});
 return {pass:true,checks,timings};
}
export function pointerReturnNegatives(source){
 const mutations=[
  ['early acquisition',s=>replaceCode(s,'||framePointerInsideScreen(e.screenX,e.screenY,screen)','')],
  ['unlock on virtual screen return',s=>replaceCode(s,"if(dx||dy){lock.x+=dx;lock.y+=dy;frameLockedEvent('pointermove',lock,e);}","if(dx||dy){lock.x+=dx;lock.y+=dy;frameLockedEvent('pointermove',lock,e);document.exitPointerLock();}")],
  ['missing release',s=>replaceCode(s,'if(doc.pointerLockElement)doc.exitPointerLock();','')],
  ['lost pending movement',s=>replaceCode(s,'lock.x+=e.clientX-lock.nativeX;','')],
  ['discard first ordinary sample',s=>replaceCode(s,'lock.recenter=false;const w=document.defaultView','lock.recenter=false;return;const w=document.defaultView')],
  ['inspect only the first sample',s=>replaceCode(s,'for(const sample of moves)','for(const sample of moves.slice(0,1))')],
  ['re-arm on delayed lock notification',s=>replaceCode(s,'if(lock.pending){lock.pending=false;lock.recenter=true;}','lock.pending=false;lock.recenter=true;')],
  ['discard mixed residual',s=>replaceCode(s,'dx-=rx;dy-=ry;','if(best<Infinity){dx=0;dy=0;}')],
  ['unexpected loss ignored',s=>replaceCode(s,'else if(lock&&!lock.pending){','else if(false){')]
 ];
 for(const [name,mutate]of mutations){const changed=mutate(source);assert.notEqual(changed,source,name);assert.throws(()=>pointerReturnChecks(changed),undefined,name);}return mutations.map(x=>x[0]);
}

// Selection gizmo state
export async function selectionGizmoStateChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Actual native update/cleanup functions with document-independent SVG stubs; no GPU.

const sourcePath=process.argv.includes('--source')?process.argv[process.argv.indexOf('--source')+1]:new URL('../index.html',import.meta.url);
const html=await readFile(sourcePath,'utf8'),checks=[];
const update=extractFunction(html,'updateHandles');
const hide=extractFunction(html,'hideGizmo');
const check=(name,fn)=>{fn();checks.push(name);};
function fixture(options={}){
 const overlays=Array.from({length:6},(_,view)=>({view,parentNode:{nodeName:'BODY',document:view<4?'main':'popup-'+view},style:{display:'block'},children:['handle','flash'],replaceChildren(){this.children=[];}}));
 const state={splineRecordBatch:null,preserveSelectionTags:false,selectionSignature:'',transformHudSignature:'',selectionGeneration:1,poseEpoch:1,coordinateMode:'world',pivotEditing:false,selectionScope:'objects',objectSelection:[],selectedMesh:null,selectionBox:null,nativeIOBusy:false,scene:{meshes:[]},handles:{hidden:false},lastGizmoState:{view:4},gizmoViews:new Map(overlays.map((s,i)=>[i,s])),gizmoViewStates:new Map(overlays.map((s,i)=>[i,{view:i,shapes:['stale']}]))};
 const counters={draw:0,notify:0,plugin:0};let aux=null,plugin=null;const sandbox={...state,window:{FrameSpline:{drawing:false},dispatchEvent(){}},CustomEvent:class {},currentSelectionMeshes:()=>[],auxiliaryState:()=>aux,splineComponentHash:()=>null,FramePlugins:{dispatch:()=>plugin},drawGizmo(){counters.draw++;},notifyTransformUI(){counters.notify++;}};Object.assign(sandbox,options);vm.createContext(sandbox);vm.runInContext(hide+'\n'+update+'\nthis.update=updateHandles;',sandbox);return {sandbox,overlays,counters,aux:value=>aux=value,plugin:value=>plugin=value};
}
check('Empty selection clears all body-owned main and popup SVGs and hit caches',()=>{const f=fixture();f.sandbox.update();assert.equal(f.sandbox.handles.hidden,true);assert.ok(f.overlays.every(s=>s.style.display==='none'&&!s.children.length));assert.equal(f.sandbox.lastGizmoState,null);assert.equal(f.sandbox.gizmoViewStates.size,0);assert.equal(f.counters.draw,0);});
check('Repeated deselection remains clear',()=>{const f=fixture();for(let i=0;i<20;i++)f.sandbox.update();assert.ok(f.overlays.every(s=>!s.children.length));assert.equal(f.sandbox.gizmoViewStates.size,0);});
const box={min:[0,0,0],max:[1,1,1],center:[.5,.5,.5]};
check('Ordinary selected object still draws and updates its transform HUD',()=>{const f=fixture({objectSelection:['cube'],selectionBox:box});f.sandbox.update();assert.equal(f.sandbox.handles.hidden,false);assert.equal(f.counters.draw,1);assert.equal(f.counters.notify,1);});
for(const [name,options] of [['Empty components',{selectionScope:'components',selectedMesh:{hash:'mesh'},selectionBox:null}],['No scene',{scene:null}],['Disabled operation',{nativeIOBusy:true,objectSelection:['cube'],selectionBox:box}],['Spline drawing',{window:{FrameSpline:{drawing:true},dispatchEvent(){}},objectSelection:['cube'],selectionBox:box}]])check(name+' clears stale overlays',()=>{const f=fixture(options);f.sandbox.update();assert.ok(f.overlays.every(s=>s.style.display==='none'&&!s.children.length));assert.equal(f.sandbox.lastGizmoState,null);});
check('Selected light helper keeps its native auxiliary gizmo',()=>{const f=fixture();f.aux({kind:'light',box});f.sandbox.update();assert.equal(f.sandbox.handles.hidden,false);assert.equal(f.counters.draw,1);});
check('Plugin selection without ordinary object selection keeps its native gizmo',()=>{const f=fixture({selectionBox:box});f.plugin({hash:'plugin'});f.sandbox.update();assert.equal(f.sandbox.handles.hidden,false);assert.equal(f.counters.draw,1);});
check('Escape deselection synchronizes the normal native selection queue',()=>assert.ok(hasCode(html,"if(e.key==='Escape'){stop();frameObjectSelectionAction();selected.clear();selectedTags.clear();selectedTag=null;focusId=anchorId=anchorTag=null;refreshSelection();frameSelectEngineObjects(false);}")));
check('Body-owned gizmos retain their original stacking above helper hits',()=>assert.match(html,/\.frame-gizmo\{position:fixed;z-index:35;/));
check('Open-view icon is darker without resizing geometry or changing hover',()=>{assert.match(html,/\.view \.frame-view-open\{[^}]*width:16px;height:16px[^}]*color:#777!important/);assert.match(html,/\.frame-view-open:hover\{color:#aaa!important/);assert.match(html,/\.frame-view-open svg\{display:block;width:16px;height:16px\}/);});
console.log(JSON.stringify({pass:true,checks:checks.length,names:checks,indexSHA256:createHash('sha256').update(html).digest('hex'),hardwareGPUValidated:false},null,2));
    return finalizeCapturedScript("selectionGizmoState", _logs, _exitCode);
  })();
}

// Selection bounds flash
export async function selectionBoundsFlashChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),source=extractFunction(html,'projectedBoundsFlash'),checks=[],timings=[],test=(name,fn)=>{try{fn();checks.push({name,pass:true});}catch(e){checks.push({name,pass:false,error:e.stack});}};
 const e={scene:{center:[0,0,0],scale:1},viewIndex:0,frameViewKind:i=>i===4?0:i,zoom:1,cameraFocal:()=>1,orbitOffset:[0,0,0],panX:0,panY:0,rotatePoint:p=>[p[0],p[1],3.2-p[2]],frameWasm:globalThis.frameWasm,FrameWasmCore:globalThis.frameWasm};vm.createContext(e);vm.runInContext(source,e);
 const rect={left:31,top:29,width:400,height:200},box=(min,max)=>({min,max}),run=(b,clip=[.1,10])=>e.projectedBoundsFlash(b,rect,clip),segments=d=>(d.match(/M[^M]+/g)||[]).map(s=>s.slice(1).split('L').map(p=>p.split(',').map(Number))),bounded=d=>{for(const line of segments(d))for(const p of line){assert.ok(p.every(Number.isFinite));assert.ok(p[0]>=-1e-8&&p[0]<=400+1e-8&&p[1]>=-1e-8&&p[1]<=200+1e-8,JSON.stringify(p));}};
 test('Visible box retains twelve original edges and exact local viewport projection',()=>{const d=run(box([-.4,-.3,2],[.4,.3,3]));assert.equal(segments(d).length,12);for(const [i,value]of segments(d)[0].flat().entries())assert.ok(Math.abs(value-[180,115,220,115][i])<1e-10);bounded(d);});
 test('Wholly behind camera boxes draw no mirrored feedback',()=>assert.equal(run(box([-.1,-.1,-3],[.1,.1,-2])),''));
 test('Near-plane crossing retains visible edge portions and no inverted segment',()=>{const d=run(box([-.02,-.02,-1],[.02,.02,2]));bounded(d);assert.equal(segments(d).length,8);for(const line of segments(d))for(const p of line)assert.ok(p[0]>179&&p[0]<221);});
 test('Far-plane rejection and crossing use the same camera range',()=>{assert.equal(run(box([-.1,-.1,11],[.1,.1,12])), '');const d=run(box([-.1,-.1,9],[.1,.1,12]));assert.equal(segments(d).length,8);bounded(d);});
 test('All four side planes trim feedback to the viewport',()=>{for(const b of [box([-20,-.2,1],[20,.2,2]),box([-.2,-20,1],[.2,20,2])]){const d=run(b);assert.ok(d);bounded(d);}assert.equal(run(box([20,20,1],[30,30,2])), '');});
 test('Zero depth and degenerate flat bounds cannot emit NaN or Infinity',()=>{for(const b of [box([0,0,0],[0,0,0]),box([-1,-1,0],[1,1,1]),box([0,0,1],[0,0,1])])bounded(run(b));});
 test('Nonfinite metadata never reaches SVG',()=>assert.equal(run(box([NaN,0,1],[Infinity,1,2])), ''));
 test('Additional Perspective views keep perspective clipping',()=>{const b=box([-.1,-.1,-3],[.1,.1,-2]);e.viewIndex=4;assert.equal(run(b),'');e.viewIndex=0;});
 test('Orthographic keeps negative-depth bounds within its signed clipping range',()=>{e.viewIndex=1;const d=run(box([-.4,-.3,-3],[.4,.3,-2]),[-10,10]);assert.equal(segments(d).length,12);bounded(d);e.viewIndex=0;});
 test('Pan and orbit offsets participate before frustum clipping',()=>{e.panX=100;assert.equal(run(box([-.1,-.1,1],[.1,.1,2])), '');e.panX=0;e.orbitOffset=[0,0,5];assert.equal(run(box([-.1,-.1,1],[.1,.1,2])), '');e.orbitOffset=[0,0,0];});
 test('Negative control catches the old unbounded perspective divide',()=>{const old=p=>[(p[0]/p[2]/2+1)*200,(1-p[1]/p[2])*100],a=old([1,1,.00001]);assert.ok(a[0]>1000000);bounded(run(box([1,1,-1],[2,2,.00001])));});
 test('Shipped feedback consumes native per-view clipping and the shared bounds index',()=>{
  const flashHit=findCode(html,'performance.now()<boundsFlashUntil');assert.ok(flashHit);
  const draw=extractFunction(html,'drawGizmo');
  const clipRead=extractBetween(draw,'const clip=clippingPlanes();','let signs=mode3D');
  assert.ok(draw.indexOf(clipRead)<findCode(draw,'performance.now()<boundsFlashUntil').start);
  const binding=clipRead+extractBetween(html,'const boundsIndex=objectSelection.length>8?boundsOwnerIndex():null;','svg.append(path);',flashHit.start);
  assert.ok(hasCode(binding,'objectSelectionBounds(h,boundsIndex)'));
  e.objectOccurrenceTransform=()=>null;vm.runInContext(extractFunction(html,'objectSelectionBounds'),e);
  const project=e.projectedBoundsFlash;try{for(const count of [2,10]){const clip=[.125,9],index={},calls=[],projections=[],attributes=[],selection=Array.from({length:count},(_,i)=>'owner'+i),visible=box([-.2,-.1,2],[.2,.1,3]);let indexReads=0;Object.assign(e,{rect,objectSelection:selection,clippingPlanes:()=>clip,boundsOwnerIndex:()=>{indexReads++;return index;},nodeBounds:(hash,shared)=>{calls.push([hash,shared]);return visible;},path:{setAttribute:(name,value)=>attributes.push([name,value])},projectedBoundsFlash:(bounds,viewport,range)=>{projections.push([bounds,viewport,range]);return project(bounds,viewport,range);}});vm.runInContext('(()=>{'+binding+'})()',e);assert.equal(indexReads,count>8?1:0);assert.deepEqual(calls.map(c=>c[0]),selection);assert.ok(calls.every(c=>c[1]===(count>8?index:null)));assert.equal(projections.length,count);assert.ok(projections.every(([bounds,viewport,range])=>bounds===visible&&viewport===rect&&range===clip));assert.deepEqual(attributes,[['d',selection.map(()=>project(visible,rect,clip)).join('')]]);}}finally{e.projectedBoundsFlash=project;}
 });
 test('Rolled and rotated camera uses the existing native projection basis',()=>{const rotate=extractFunction(html,'rotatePoint');Object.assign(e,{yaw:.7,pitch:-.3,cameraRoll:1.2});vm.runInContext(rotate,e);bounded(run(box([-20,-20,-20],[20,20,20])));e.rotatePoint=p=>[p[0],p[1],3.2-p[2]];});
 test('Surrounding AABB emits four viewport-bounded edges without affecting outside boxes or framed helpers',()=>{
  for(const b of [box([-20,-20,-20],[20,20,20]),box([-100,-100,1],[100,100,2])]){const d=run(b);assert.equal(segments(d).length,4);bounded(d);}
  assert.equal(run(box([15,15,1],[20,20,2])),'');
  e.FM={point:(_,p)=>p};
  assert.equal(e.projectedBoundsFlash(box([-100,-100,1],[100,100,2]),rect,[.1,10],[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]),'');
 });
 test('Flash latches pending Infinity before first paint',()=>{
  const flashFn=extractFunction(html,'flashObjectBounds');
  const fenv={boundsFlash:0,boundsFlashUntil:0};vm.createContext(fenv);vm.runInContext(flashFn+';flashObjectBounds();',fenv);
  assert.equal(fenv.boundsFlash,1);assert.equal(fenv.boundsFlashUntil,Infinity);
 });
 test('Feedback projection reads only existing bounds and camera metadata',()=>assert.doesNotMatch(source,/readGeometry|nativeReadGPU|createBuffer|scene\.meshes|\.positions|\.indices/));
 const b=box([-2,-2,-1],[2,2,3]);for(let i=0;i<100;i++)run(b);const t=performance.now();for(let i=0;i<10000;i++)run(b);const ms=performance.now()-t;timings.push({name:'10000 completed box feedback projections',ms,budgetMs:1500});test('Completed feedback CPU budget',()=>assert.ok(ms<1500,`${ms} ms`));
 return {pass:checks.every(c=>c.pass),checks,timings};
}

// Object marquee
export async function objectMarqueeChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[],check=(name,fn)=>{fn();checks.push({name,pass:true});};
 try{
  const source=extractFunction(html,'marqueeSegmentHit'),segment=Function('FrameWasmCore',source+';return marqueeSegmentHit;')(globalThis.frameWasm),planes=[[1,0,-.1,0],[-1,0,.2,0],[0,1,-.1,0],[0,-1,.2,0],[0,0,1,-.01],[0,0,-1,10]];
  check('A diagonal spline misses empty corners of its bounding box',()=>assert.equal(segment([0,0,1,1],[1,1,1,1],[[1,0,0,-.1],[-1,0,0,.2],[0,1,0,-.8],[0,-1,0,.9],[0,0,1,0]]),false));
  check('Former bounding-box acceptance fails the empty-corner oracle',()=>{const oldBoundsHit=(a,b,r)=>Math.max(a[0],b[0])>=r[0]&&Math.min(a[0],b[0])<=r[2]&&Math.max(a[1],b[1])>=r[1]&&Math.min(a[1],b[1])<=r[3];assert.equal(oldBoundsHit([0,0],[1,1],[.1,.8,.2,.9]),true);assert.equal(segment([0,0,1,1],[1,1,1,1],[[1,0,0,-.1],[-1,0,0,.2],[0,1,0,-.8],[0,-1,0,.9]]),false);});
  check('Segment crossing a rectangle hits without an enclosed endpoint',()=>assert.equal(segment([0,.15,1,1],[1,.15,1,1],planes),true));
  check('Behind-camera projected overlap is rejected',()=>assert.equal(segment([-.15,-.15,-1,1],[-.16,-.16,-1,1],planes),false));
  check('Near-plane crossing is clipped rather than mirrored or wholly rejected',()=>{assert.equal(segment([.15,.15,1,1],[-.15,-.15,-1,1],planes),true);assert.equal(segment([2,2,1,1],[.15,.15,-1,1],planes),false);});
  check('Far plane rejects invisible curves',()=>assert.equal(segment([3,3,20,1],[3.5,3.5,20,1],planes),false));
  check('Boundary contact and stationary visible spline points remain hits',()=>{assert.equal(segment([.1,.1,1,1],[.1,.1,1,1],planes),true);assert.equal(segment([0,0,1,1],[0,0,1,1],planes),false);});
  const ownerSource=extractFunction(html,'marqueeObjectOwners'),owners=Function('helperShown',ownerSource+';return marqueeObjectOwners;')(h=>h!=='hidden'),objects=[{hash:'group'},{hash:'leaf',parent:'group'},{hash:'sibling',parent:'group'},{hash:'unrelated'},{hash:'hidden'}];
  check('Ancestor Null/Group owners are not selected by descendant hits',()=>assert.deepEqual(owners(new Set(['leaf']),objects),['leaf']));
  check('Empty rectangles do not inherit an unrelated group bounding box',()=>assert.deepEqual(owners(new Set(),objects),[]));
  check('Visibility is preserved and cyclic metadata cannot loop forever',()=>assert.deepEqual(owners(new Set(['hidden','a']),[...objects,{hash:'a',parent:'b'},{hash:'b',parent:'a'}]),['a']));
  check('Object selection reuses GPU geometry, never reads polygon arrays or allocates element bitsets',()=>{const s=extractFunction(html,'selectObjectRectangle');assert.ok(hasCode(s,'m.positions'));assert.ok(hasCode(s,'m.indices'));assert.ok(hasCode(s,'marqueeObjectOwners'));assert.doesNotMatch(s,/readGeometry|nativeReadGPU|boxEntry|selected element bitset/);assert.ok(hasCode(s,'Math.max(16,candidates.length*4)'));});
  check('GPU clipping uses all six homogeneous planes before perspective division',()=>{const s=extractBetween(html,"label:'object rectangle geometry intersection'",'for(const module of [pick,overlay,objectPick]');assert.match(s,/k<6u/);assert.match(s,/return p\.z/);assert.match(s,/return p\.w-p\.z/);assert.match(s,/rectangleProject\(index\(\(f%box\.mesh\.z\)\*3u\+i\)/);assert.doesNotMatch(s,/p\.xy\/p\.w/);});
  const helperSource=extractBetween(html,'function createFrameNodeLookup(','let frameLoadNodeIndex=')+'\n'+extractFunction(html,'nativeHelperShape'),helperNodes=[{nativeHash:'target',type:'target'},{nativeHash:'camera',type:'render',params:{'resolution x':16,'resolution y':9}},{nativeHash:'active',type:'render'},{nativeHash:'light',type:'infinite'}],identity=[1,0,0,0,0,1,0,0,0,0,1,0,10,20,30,1],math={point:(m,p,w=1)=>p.map((v,i)=>v+(w?m[12+i]:0)),unit:p=>p.map(v=>v/Math.hypot(...p)),add:(a,b)=>a.map((v,i)=>v+b[i]),scale:(p,n)=>p.map(v=>v*n)},shape=Function('FrameWasmCore','nodes','objectWorld','cameraConfig','worldPerPixel','scene','FM',helperSource+';return nativeHelperShape;')(globalThis.frameWasm,helperNodes,()=>identity,()=>helperNodes[2],()=>2,{lightObjects:['light']},math);
  check('Native Target reuses its exact 7 CSS px circular helper shape',()=>assert.deepEqual(shape('target'),{points:[[10,20,30]],radius:7}));
  check('Inactive Camera reuses all eight original edges and active Camera stays excluded',()=>{const q=shape('camera');assert.equal(q.points.length,5);assert.equal(q.edges.length,8);assert.deepEqual(q.points[0],[10,20,30]);assert.equal(q.points[1][0],98);assert.equal(shape('active'),null);});
  check('Infinite Light reuses its original 62 CSS px arrow',()=>{const q=shape('light');assert.equal(q.points.length,4);assert.deepEqual(q.edges,[[0,1],[1,2],[1,3]]);assert.deepEqual(q.points[1],[134,20,30]);});
  const helperStart=performance.now();for(let i=0;i<10000;i++)shape('light');const helperMs=performance.now()-helperStart;timings.push({name:'10000 native helper shape evaluations',ms:helperMs,budgetMs:500});check('Native helper selection metadata work is bounded',()=>assert.ok(helperMs<500));
  const t=performance.now();let hits=0;for(let i=0;i<100000;i++)hits+=segment([0,.15,1,1],[1,.15,1,1],planes);const ms=performance.now()-t;timings.push({name:'100000 spline segment intersections',ms,budgetMs:500});check('Completed spline intersection latency',()=>{assert.equal(hits,100000);assert.ok(ms<500);});
  return {pass:true,checks,timings};
 }catch(error){return {pass:false,checks,timings,error:error.stack};}
}

// Viewport pointer priority
export function pointerPriorityChecks(source){
 const checks=[];const check=(name,value)=>{assert.ok(value,name);checks.push(name);};
 const css=selector=>{const text=source.match(new RegExp(selector.replace(/[.*+?^${}()|[\]\\]/g,'\\$&')+'\\{([^}]+)\\}'))?.[1];assert.ok(text,selector);return Object.fromEntries(text.split(';').filter(Boolean).map(s=>s.split(':')));};
 const motion=css('.frame-motion'),keys=css('.frame-motion [data-motion-key]'),gizmo=css('.frame-gizmo');
 check('Only the editable motion children receive pointer events',motion['pointer-events']==='none'&&keys['pointer-events']==='all');
 check('Motion keys are above the transform gizmo',+motion['z-index']>+gizmo['z-index']);
 check('Ordinary gizmo keeps native priority above helper overlays',gizmo['z-index']==='35');
 const state='const polygonTools={mode:null,line:[],view:0,soft:false,radius:100,visibleOnly:true};';
 const stateAt=findCode(source,state),updateAt=findCode(source,'function updateHandles()');
 check('Single tool state initializes before gizmo consumers',countCode(source,state)===1&&!!stateAt&&!!updateAt&&stateAt.start<updateAt.start);
 const draw=extractBetween(source,'function drawGizmo(){','const active=viewIndex')+'paint++;}';
 for(const mode of [null,'loop','soft','bridge','closeHole','lineCut'])for(const hidden of [false,true])for(const frame of [null,{}]){
  const scope={polygonTools:{mode},handles:{hidden},selectionFrame:()=>frame,FramePlugins:{drawOverlays(){}},hideGizmo(){scope.hides++;},hides:0,paint:0};vm.runInNewContext(draw+';drawGizmo()',scope);
  const suppress=!frame||hidden||['loop','lineCut','bridge','closeHole'].includes(mode);check('Gizmo render admission '+JSON.stringify({mode,hidden,frame:!!frame}),scope.hides===(suppress?1:0)&&scope.paint===(suppress?0:1));
 }
 const end=extractFunction(source,'endPolygonTool');
 for(const mode of [null,'loop','soft','bridge','closeHole','lineCut']){
  const scope={polygonTools:{mode,line:[1],pendingPoints:2},bridgeGesture:null,polygonToolGeneration:1,polygonClickGesture:{},loopPreview:{},loopRevision:1,cutSnapRequest:0,insertMarker:{hidden:false},drawPolygonGuide(){scope.guides++;},drawGizmo(){scope.gizmos++;},guides:0,gizmos:0};vm.runInNewContext(end+';endPolygonTool()',scope);
  check('Tool exit clears native state '+mode,scope.polygonTools.mode===null&&scope.polygonTools.line.length===0&&scope.polygonTools.pendingPoints===0&&scope.polygonClickGesture===null&&scope.loopPreview===null&&scope.loopRevision===2&&scope.guides===1);
  check('Leaving a pointer-owned tool immediately restores gizmo '+mode,scope.gizmos===(['loop','lineCut','bridge','closeHole'].includes(mode)?1:0));
 }
 const tool=extractFunction(source,'polygonTool');
 for(const mode of ['loop','soft','bridge','closeHole','lineCut']){
  const scope={mode,polygonTools:{mode:null,view:0,soft:false},viewIndex:2,scene:{meshes:[]},selectedMesh:{},selectedMeshes:[{}],selectionScope:'components',endPolygonTool(){},startBridge(){},startCloseHole(){},closeSelectedPolygonHoles:async()=>{},editError(){},FrameGeometry:{endBevel(){},endOutline(){}},activateTab(){},renderAttributes(){},notifyTransformUI(){},draw(){},hideGizmo(){scope.hides++;},hides:0};vm.runInNewContext(tool+';polygonTool(mode)',scope);
  check('Interactive polygon tools receive pointer priority synchronously '+mode,scope.hides===(['loop','lineCut','bridge','closeHole'].includes(mode)?1:0));
  check('Tool activation preserves mode, view and soft semantics '+mode,scope.polygonTools.mode===(mode==='soft'?null:mode)&&scope.polygonTools.view===2&&scope.polygonTools.soft===(mode==='soft'));
 }
 return checks;
}
export function pointerPriorityNegatives(source){const mutations=[
 ['lower motion priority',s=>s.replace('.frame-motion{position:fixed;z-index:36;','.frame-motion{position:fixed;z-index:8;')],
 ['whole motion overlay captures pointers',s=>s.replace('.frame-motion{position:fixed;z-index:36;pointer-events:none','.frame-motion{position:fixed;z-index:36;pointer-events:all')],
 ['motion keys disabled',s=>s.replace('.frame-motion [data-motion-key]{pointer-events:all','.frame-motion [data-motion-key]{pointer-events:none')],
 ['gizmo loses helper priority',s=>s.replace('.frame-gizmo{position:fixed;z-index:35;','.frame-gizmo{position:fixed;z-index:7;')],
 ['loop render suppression missing',s=>replaceCode(s,"||['loop','lineCut','bridge','closeHole'].includes(polygonTools.mode)){hideGizmo();return;}",'){hideGizmo();return;}')],
 ['all tools suppress gizmo',s=>replaceCode(s,"||['loop','lineCut','bridge','closeHole'].includes(polygonTools.mode)){hideGizmo();return;}","||polygonTools.mode){hideGizmo();return;}")],
 ['no immediate loop admission',s=>replaceCode(s,"if(['loop','lineCut','bridge','closeHole'].includes(mode))hideGizmo();",'')],
 ['no immediate gizmo restoration',s=>replaceCode(s,'if(hadToolGizmo)drawGizmo();','')],
 ['other tool exit also redraws',s=>replaceCode(s,'if(hadToolGizmo)drawGizmo();','drawGizmo();')],
 ['soft behavior changed',s=>replaceCode(s,"polygonTools.soft=!polygonTools.soft;polygonTools.mode=null;","polygonTools.soft=!polygonTools.soft;polygonTools.mode='soft';")]
 ];for(const [name,mutate]of mutations){const changed=mutate(source);assert.notEqual(changed,source,name);assert.throws(()=>pointerPriorityChecks(changed),undefined,name);}return mutations.map(x=>x[0]);}

// Viewport connected routing
export async function viewportConnectedRoutingChecks(){
 const html=await readFile(new URL('../index.html',import.meta.url),'utf8'),checks=[],timings=[];
 const source=extractBetween(html,'function viewportConnectedDoubleClick(','new ResizeObserver('),place=extractFunction(html,'framePlaceOverlay'),old="$('frame-engine-host').addEventListener('dblclick',event=>{event.preventDefault();event.stopImmediatePropagation();const view=frameViewportAt(event.clientX,event.clientY);if(view!==null&&activateFrameView(view)&&!event.altKey&&!FrameSpline.drawing){if(drag?.vertexPending){drag.cancelled=true;drag=null;orbitGeneration++;}selectConnected(event.clientX,event.clientY,frameSelectionOperation(event));}},true);";
 function setup(code=source){
  const calls=[],docs=[],views=new Map();let stopped=false;
  function element(kind,parent=null,doc=null){return {kind,parentNode:parent,ownerDocument:doc||parent?.ownerDocument,listeners:[],append(el){el.parentNode=this;el.ownerDocument=this.ownerDocument;},addEventListener(type,fn,capture){this.listeners.push({type,fn,capture});},matches(selectors){return selectors.split(',').some(s=>({'.frame-viewport-canvas':'canvas','.view[data-view]':'view'})[s]===this.kind);},closest(selectors){const kinds={'#frame-engine-host':'host','.frame-gizmo':'gizmo','.view[data-view]':'view','input':'input','textarea':'textarea','select':'select','button':'button','[contenteditable]':'editable','#menu':'menu','.frame-plugin-overlay':'plugin','.frame-view-open':'open'};for(let n=this;n;n=n.parentNode)if(selectors.split(',').some(s=>kinds[s]===n.kind))return n;return null;}};}
  function document(id){const doc=element('document');doc.ownerDocument=doc;doc.id=id;doc.body=element('body',doc,doc);docs.push(doc);const view=element('view',doc.body,doc);view.index=id;views.set(id,view);return doc;}
  const main=document(0),detached=document(4),host=element('host',views.get(0)),canvas=element('canvas',host),gizmo=element('gizmo',host),path=element('path',gizmo),other=element('panel',main.body),row=element('row',other),menu=element('menu',main.body);
  const env={$:()=>host,frameViewElement:i=>views.get(i),frameViewportAt:(x,y,doc=main)=>x>=10&&x<110&&y>=10&&y<110?doc.id:null,activateFrameView:i=>{env.active=i;return !env.rejectActivation;},FrameSpline:{drawing:false},drag:null,orbitGeneration:0,frameSelectionOperation:e=>e.ctrlKey||e.metaKey?'toggle':e.shiftKey?'add':'replace',selectConnected:(...a)=>calls.push(a),FrameViewWindows:{onDocument(type,fn,capture){for(const doc of docs)doc.addEventListener(type,fn,capture);}}};
  vm.createContext(env);vm.runInContext(place+'\n'+code,env);
  function dispatch(target,extra={}){stopped=false;const e={target,button:0,clientX:50,clientY:50,preventDefault(){this.prevented=true;},stopImmediatePropagation(){stopped=true;},...extra},chain=[];for(let n=target;n;n=n.parentNode)chain.push(n);for(const n of [...chain].reverse())for(const l of n.listeners)if(l.capture&&!stopped)l.fn(e);for(const n of chain)for(const l of n.listeners)if(!l.capture&&!stopped)l.fn(e);return e;}
  return {env,calls,main,detached,host,canvas,gizmo,path,row,menu,other,views,element,dispatch};
 }
 const test=(name,fn)=>{try{fn();checks.push({name,pass:true});}catch(e){checks.push({name,pass:false,error:e.stack});}};
 test('Gizmo capture keeps scale arms above direct controls and forwards every other Alt press',()=>{
  let capture,forwarded,hits;
  const svg={classList:{add(){}},dataset:{},setAttribute(){},addEventListener(kind,fn,cap){if(kind==='pointerdown'&&cap===true)capture=fn;}};
  const scope={FrameWasmCore:globalThis.frameWasm,document:{createElementNS:()=>svg},svgNS:'svg',frameViewNames:['Persp'],
    frameViewKind:()=>0,gizmoViews:new Map(),handles:{append(){}},bindViewGizmo(){},selectionScope:'components',
    elementMode:'vertex',selectionBox:null,polygonClickGesture:null,pivotEditing:false,activateFrameView:()=>true,
    PointerEvent:class{},canvas:{dispatchEvent(){forwarded++;}},hitSpline(){hits++;return true;}};
  vm.runInNewContext(extractFunction(html,'createViewGizmo')+';createViewGizmo(0);',scope);
  function press(part,altKey=false,button=0){
    forwarded=hits=0;
    capture({target:{closest:()=>({dataset:{part}})},button,buttons:1,altKey,preventDefault(){},stopImmediatePropagation(){}});
    return [forwarded,hits];
  }
  assert.deepEqual(press('scale0'),[0,0]);
  assert.deepEqual(press('move01'),[1,1]);
  assert.deepEqual(press('scale'),[0,0]);
  assert.deepEqual(press('scale1',true),[0,0]);
  assert.deepEqual(press('scale',true),[1,0]);
  assert.deepEqual(press('move01',true),[1,0]);
  assert.deepEqual(press('scale1',false,1),[1,0]);
  scope.pivotEditing=true;
  assert.deepEqual(press('scale1',true),[1,0]);
 });
 test('A crossed gizmo drag threshold stays latched after returning to the start',()=>{
  const code=extractBetween(html,'function applyGizmoEvent(g,event){',"if (g.ctrl && g.scope === 'objects' && !g.editPivot && !g.copyPromise)")+'}';
  for(const [ctrl,edge] of [[false,2],[true,6]]){
    const g={scope:'spline',ctrl,startX:100,startY:100};
    let preempts=0,checks=0;
    const apply=new Function('gizmoSession','FrameWasmCore','pathTracerPreemptForInput',code+';return applyGizmoEvent;')(
      g,{gestureDragThreshold(...args){checks++;return globalThis.frameWasm.gestureDragThreshold(...args);}},()=>preempts++);
    const move=dx=>apply(g,{clientX:100+dx,clientY:100,pointerType:'mouse'});
    move(edge-0.25);assert.ok(!g.moved);move(edge);assert.equal(g.moved,true);
    move(0);assert.equal(g.moved,true);assert.equal(preempts,1);assert.equal(checks,2);
  }
 });
 test('Curves waits for the shared core before painting',()=>{
  const paint=extractFunction(html,'framePaintCurves');
  const c={open:true,canvas:{get clientWidth(){throw Error('canvas touched');}}};
  const draw=new Function('frameCurves','globalThis',paint+';framePaintCurves();');
  draw(c,{});
  draw(c,{frameWasm:{isReady:()=>false}});
  assert.throws(()=>draw(c,globalThis),/canvas touched/);
  assert.ok(hasCode(html,'const coreReady=FrameWasmCore.ready.then(()=>{frameDrawCurves();'));
 });
 test('Curves paints and picks all handle triangles in shared XY order',()=>{
  const pivot={f:0,v:0,angle:0},c={drag:{displayPivot:pivot},xy:()=>[0,0],gizmoHits:[]};
  const colors=[],ctx={beginPath(){},moveTo(){},lineTo(){},closePath(){},fill(){colors.push(this.fillStyle);}};
  new Function('frameCurves','frameGizmoOpacity','$','ctx',extractFunction(html,'frameCurvesGizmoScreenBasis')+
    extractFunction(html,'frameCurvesPaintGizmo')+';frameCurvesPaintGizmo(ctx);')(c,{normal:.4},()=>({classList:{contains:()=>false}}),ctx);
  assert.deepEqual(colors,['#ffffff','#ff1111','#00aa00','#ffaaaa','#aaffaa','#ccaa00','#1122ff']);
  assert.deepEqual(c.gizmoHits.map(h=>[h.part,h.triangles.length]),[['S',2],['X',2],['Y',2],['SX',2],['SY',2],['XY',5],['RZ',11]]);
 });
 const specs=globalThis.frameWasm.gizmoCanonicalTables().views[2],part=vm.runInNewContext('('+extractFunction(html,'gizmoPart')+')');
 for(const storage of ['auto','texture'])for(const mode of ['polygon','vertex','edge'])test(storage+' '+mode+' XY/world has filled move01 and no plain move',()=>{
  const parts=Array.from(specs,row=>part(row.handle));assert.ok(parts.includes('move01'));assert.ok(!parts.includes('move'));
  assert.ok(hasCode(html,"if(differs&&(!frameViewKind(i)||coordinateMode==='object'))"));
  assert.equal(vm.runInNewContext("differs&&(!frameViewKind(i)||coordinateMode==='object')",{differs:true,frameViewKind:()=>2,i:2,coordinateMode:'world'}),false);
  assert.ok(hasCode(html,"path.setAttribute('fill','#'+color.toString"));
 });
 test('Old shipped host route demonstrably loses relocated gizmo events',()=>{const s=setup(old);s.dispatch(s.canvas);assert.equal(s.calls.length,1);s.env.framePlaceOverlay(s.gizmo,0);s.dispatch(s.path);assert.equal(s.calls.length,1);assert.equal(s.gizmo.parentNode,s.main.body);});
 test('Shipped overlay relocation is still body-level, not a test-only topology',()=>assert.ok(hasCode(html,'framePlaceOverlay(createViewGizmo(i)||gizmoViews.get(i),i)')));
 for(const target of ['canvas','gizmo','path'])test('Exactly one dispatch for '+target,()=>{const s=setup();s.env.framePlaceOverlay(s.gizmo,0);const e=s.dispatch(s[target]);assert.equal(s.calls.length,1);assert.equal(e.prevented,true);});
 test('Canvas to body overlay common target is admitted inside viewport',()=>{const s=setup();s.env.framePlaceOverlay(s.gizmo,0);s.dispatch(s.main.body);assert.equal(s.calls.length,1);});
 test('Body and viewport events outside view bounds are ignored',()=>{const s=setup();for(const t of [s.main.body,s.canvas,s.path])s.dispatch(t,{clientX:500});assert.equal(s.calls.length,0);});
 for(const target of ['row','menu','other'])test('Unrelated '+target+' over viewport is untouched',()=>{const s=setup();const e=s.dispatch(s[target]);assert.equal(s.calls.length,0);assert.equal(e.prevented,undefined);});
 for(const extra of [{altKey:true},{button:1},{button:2}])test('Excluded gesture '+JSON.stringify(extra),()=>{const s=setup();s.dispatch(s.canvas,extra);assert.equal(s.calls.length,0);});
 for(const kind of ['input','textarea','select','button','editable','menu','plugin','open'])test('Nested UI '+kind+' inside viewport is untouched',()=>{const s=setup();s.dispatch(s.element(kind,s.host));assert.equal(s.calls.length,0);});
 test('Unrelated panel nested in view is not a surface',()=>{const s=setup();s.dispatch(s.element('panel',s.views.get(0)));assert.equal(s.calls.length,0);});
 test('Drawing and rejected activation cannot select',()=>{const s=setup();s.env.FrameSpline.drawing=true;s.dispatch(s.canvas);s.env.FrameSpline.drawing=false;s.env.rejectActivation=true;s.dispatch(s.canvas);assert.equal(s.calls.length,0);});
 for(const [extra,op]of [[{},'replace'],[{shiftKey:true},'add'],[{ctrlKey:true},'toggle'],[{metaKey:true},'toggle'],[{ctrlKey:true,shiftKey:true},'toggle']])test('Modifier operation '+JSON.stringify(extra),()=>{const s=setup();s.dispatch(s.canvas,extra);assert.equal(s.calls[0][2],op);});
 test('Detached gizmo uses owning document, not stale active document',()=>{const s=setup();s.env.framePlaceOverlay(s.gizmo,4);s.path.ownerDocument=s.detached;s.dispatch(s.path);assert.equal(s.env.active,4);assert.equal(s.calls.length,1);});
 test('Passive view uses the common document route',()=>{const s=setup();const passive=s.element('canvas',s.views.get(4));s.dispatch(passive);assert.equal(s.env.active,4);assert.equal(s.calls.length,1);});
 test('Pending vertex click is cancelled once before connected selection',()=>{const s=setup(),pending={vertexPending:true};s.env.drag=pending;s.dispatch(s.canvas);assert.equal(pending.cancelled,true);assert.equal(s.env.drag,null);assert.equal(s.env.orbitGeneration,1);assert.equal(s.calls.length,1);});
 test('Accepted events preserve existing selection area and traversal API',()=>{assert.doesNotMatch(source,/selectionArea\s*=|selectAll|selectionScope\s*=|readGeometry|createBuffer/);assert.equal(countCode(html,"onDocument('dblclick',viewportConnectedDoubleClick,true)"),1);assert.ok(!hasCode(html,"'frame-engine-host').addEventListener('dblclick',event=>"));});
 test('10000 completed route dispatches stay under 150ms',()=>{const s=setup();const t=performance.now();for(let i=0;i<10000;i++)s.dispatch(s.path);const ms=performance.now()-t;timings.push({name:'10000 CPU routing operations',ms,budgetMs:150});assert.equal(s.calls.length,10000);assert.ok(ms<150);});
 return {pass:checks.every(c=>c.pass),scope:'CPU source-extracted DOM ancestor/event model, not native browser or GPU',checks,timings,indexSHA256:createHash('sha256').update(html).digest('hex')};
}

// Gizmo query work
const {gizmoRegressionChecks} = ((extractFn) => {
  // Portable CPU regression: execute extracted legacy/current query algorithms with shared current appearance.
// Source strings come from the shared suite; this module performs no I/O.

function extractFunction(source,name){
  return extractFn(source,name);
}
const compile=(source,environment)=>new Function('environment','with(environment){return ('+source+');}')(environment);
const plain=value=>JSON.parse(JSON.stringify(value));
const sorted=object=>Object.fromEntries(Object.entries(object).sort(([a],[b])=>a.localeCompare(b)));
class Style{
  set cssText(value){for(const key of Object.keys(this))delete this[key];this._cssText=value;for(const item of value.split(';')){const [key,...rest]=item.split(':');if(key)this[key.replace(/-([a-z])/g,(_,c)=>c.toUpperCase())]=rest.join(':');}}
  get cssText(){return this._cssText||'';}
}
class Element{
  constructor(tag,stats){this.tagName=tag;this.stats=stats;stats.elements++;this.attrs={};this.dataset={};this.style=new Style();this.children=[];this.parent=null;this.textContent='';this.id='';this.classes=new Set();this.classList={add:name=>this.classes.add(name)};}
  setAttribute(name,value){this.attrs[name]=String(value);}
  getAttribute(name){return this.attrs[name]??null;}
  append(...children){for(const child of children){if(child.parent){const at=child.parent.children.indexOf(child);if(at>=0)child.parent.children.splice(at,1);}child.parent=this;this.children.push(child);}}
  replaceChildren(...children){for(const child of this.children)child.parent=null;this.children=[];this.append(...children);}
  querySelector(selector){return this.querySelectorAll(selector)[0]||null;}
  querySelectorAll(selector){const result=[];for(const child of this.children){if(selector[0]==='.'?child.classes.has(selector.slice(1)):child.tagName===selector)result.push(child);result.push(...child.querySelectorAll(selector));}return result;}
}
function normalizedElement(element){return {tag:element.tagName,id:element.id,attrs:sorted(element.attrs),dataset:sorted(element.dataset),style:sorted(element.style),classes:[...element.classes].sort(),text:element.textContent,children:element.children.map(normalizedElement)};}

// Homogeneous flash projection is geometrically equivalent for this fully visible
// box but may reorder floating-point arithmetic. Only that SVG path gets 1e-10px
// tolerance; command topology and every other gizmo field remain exact.
function assertSnapshot(actual,expected,name,flashRoundoff=false){
  const walk=(a,b)=>{if(!a||!b||typeof a!=='object'||typeof b!=='object')return;
    if(a.classes?.includes('frame-bounds-flash')&&b.classes?.includes('frame-bounds-flash')){const re=/-?\d+(?:\.\d+)?(?:e[+-]?\d+)?/ig,A=a.attrs.d||'',B=b.attrs.d||'',av=(A.match(re)||[]).map(Number),bv=(B.match(re)||[]).map(Number);assert.equal(A.replace(re,'#'),B.replace(re,'#'),name+' flash command topology');assert.equal(av.length,bv.length);assert.ok(av.every((v,i)=>Number.isFinite(v)&&Number.isFinite(bv[i])&&Math.abs(v-bv[i])<=1e-10),name+' flash geometric equality');a.attrs.d=B;}
    for(const key of Object.keys(a))walk(a[key],b[key]);
  };if(flashRoundoff)walk(actual,expected);assert.deepEqual(actual,expected,name+' normalized DOM/geometry/state/signature');
}

function makeFixture(source,{views=[0,1,2],active=1,kinds={},states={},pivotEditing=false,largeSegments=0,flash=false,rotateFeedback=false}={}){
  const stats={elements:0,queryCalls:0,segmentEnumerations:0,segmentKeys:0,queryEvents:[],overlays:0},configuration={frame:true,hidden:false,mode:'move',invisible:new Set(),detached:new Set(),invalidUnit:new Set(),states:{...states}},env={};
  env.globalThis={frameDatasetDiagnostics:true};
  env.frameReportDataset=compile(extractFunction(source,'frameReportDataset'),env);
  let cameraId=active;
  const selection=(id)=>configuration.states[id]||{kind:'plugin',single:false};
  const canvases=new Map(views.map(i=>[i,{fixtureName:'canvas-'+i,getClientRects:()=>configuration.detached.has(i)?[]:[{}],getBoundingClientRect:()=>({left:i*410+5,top:11,width:400,height:300,right:i*410+405,bottom:311})}]));
  const controls=new Map();
  for(const i of views){
    const segments=Object.fromEntries(Array.from({length:Math.max(1,largeSegments)},(_,n)=>['s'+n,{a:'other',b:'another',ha:[0,0,0],hb:[0,0,0]}]));
    const proxy=new Proxy(segments,{ownKeys(target){stats.segmentEnumerations++;const keys=Reflect.ownKeys(target);stats.segmentKeys+=keys.length;return keys;}});
    controls.set(i,{selection:new Set(['v']),incident:new Map(),data:{vertices:{v:[0,0,0]},segments:proxy,freeHandles:{v:{}}}});
  }
  const handles=new Element('div',stats);handles.append(new Element('button',stats),new Element('button',stats));
  Object.defineProperty(handles,'hidden',{get:()=>configuration.hidden});
  const FM={add:(a,b)=>a.map((v,i)=>v+b[i]),sub:(a,b)=>a.map((v,i)=>v-b[i]),scale:(a,k)=>a.map(v=>v*k),dot:(a,b)=>a.reduce((sum,v,i)=>sum+v*b[i],0),unit:a=>{const length=Math.hypot(...a);return a.map(v=>v/length);}};
  Object.assign(env,{cameraConfig:()=>null,selectedRoots:()=>env.objectSelection,FramePlugins:{drawOverlays(){stats.overlays++;},dispatch(name){assert.equal(name,'selection');const state=selection(cameraId);return state.kind==='plugin'?{singleControl:state.single,count:state.single?1:2}:null;}},selectionFrame:()=>configuration.frame?new Float64Array([1,0,0,0,0,1,0,0,0,0,1,0,1,2,0,1]):null,handles,polygonTools:{get mode(){return configuration.mode;}},viewIndex:active,canvas:canvases.get(active),gizmoBasis:()=>[[1,0,0],[0,1,0],[0,0,1]],gizmoViews:new Map(),gizmoViewStates:new Map(),lastGizmoState:null,gizmoSignature:'',gizmoSvg:null,frameViewSections:new Map(views.map(i=>[i,{}])),frameViewCanvases:canvases,framePlaceOverlay:svg=>svg,createViewGizmo(i){if(env.gizmoViews.has(i))return null;const svg=new Element('svg',stats);env.gizmoViews.set(i,svg);return svg;},frameViewVisible:i=>!configuration.invisible.has(i),viewStates:Object.fromEntries(views.map(i=>[i,[i,0,0]])),defaultCamera:i=>[i,0,0],captureCamera:()=>[cameraId,0,0],restoreCamera:camera=>{cameraId=camera[0];},rotatePoint:p=>[p[0]+cameraId*.15*p[2],p[1]+cameraId*.07*p[0],p[2]],scene:{scale:1,center:[0,0,0]},orbitOffset:[0,0,0],panX:0,panY:0,frameViewKind:i=>kinds[i]||0,zoom:1,cameraFocal:()=>1,worldPerPixel:()=>configuration.invalidUnit.has(env.viewIndex)?0:.02,yaw:.35,pitch:-.2,FM,objectSelection:['mesh-fixture'],perspectiveFov:45,cameraRoll:0,pivotEditing,coordinateMode:'world',boundsFlash:flash?3:0,boundsFlashUntil:flash?100:0,uvEditing:false,quantize:false,snapping:false,gizmoSession:rotateFeedback?{kind:'rotate',event:{clientX:77,clientY:88}}:null,auxiliaryState:()=>selection(cameraId).kind==='motion'?{frame:[cameraId,1,2]}:null,selectionScope:flash?'objects':'components',elementMode:'vertex',splineComponentHash:()=>cameraId,splineDisplays:{get(id){const control=controls.get(id),state=selection(id);control.data.segments.s0.a=state.kind==='tangent'?'v':'other';control.incident.set('v',state.kind==='tangent'?['s0']:[]);control.data.segments.s0.ha=state.kind==='tangent'?[1,0,0]:[0,0,0];control.data.freeHandles.v=state.kind==='free-handle'?{left:[1,0,0]}:{};return control;}},motionState:()=>selection(cameraId).kind==='motion'?{items:Array(selection(cameraId).count).fill({})}:null,svgNS:'fixture-svg',document:{createElementNS:(namespace,tag)=>{assert.equal(namespace,'fixture-svg');return new Element(tag,stats);}},performance:{now:()=>10},drawAuxiliaryShape(svg){const group=new Element('g',stats);group.dataset.auxiliaryView=String(env.viewIndex);svg.append(group);},drawGizmoFeedback(svg){const group=new Element('g',stats);group.dataset.feedbackView=String(env.viewIndex);svg.append(group);},nodeBounds:()=>({min:[-1,-1,-1],max:[1,1,1]})});
  Object.defineProperty(env,'selectionBox',{get(){const wide=selection(cameraId).kind==='wide-box';return {min:[0,0,0],max:wide?[1,0,0]:[0,0,0]};}});
  env.inverseView=()=>[1,1,1];
  const opacity=extractValue(source,'const frameGizmoOpacity=');assert.ok(opacity,'Shared native gizmo opacity');
  env.frameGizmoOpacity=new Function('return ('+opacity+');')();
  env.clippingPlanes=()=>[.001,1000];env.objectOccurrenceTransform=()=>null;if(hasCode(source,'function objectSelectionBounds('))env.objectSelectionBounds=compile(extractFunction(source,'objectSelectionBounds'),env);
  if(hasCode(source,'function projectedBoundsFlash('))env.projectedBoundsFlash=compile(extractFunction(source,'projectedBoundsFlash'),env);
  env.screenRotationSector=new Function('return ('+extractValue(source,'const screenRotationSector=')+');')();
  // The historical function addresses the same production triangles by name.
  env.frameGizmoSpecs={};env.frameGizmoGeometry={gSR:env.screenRotationSector};
  const tables=globalThis.frameWasm.gizmoCanonicalTables();
  for(const [view,kind] of ['three','XZ','XY','YZ'].entries()){
    env.frameGizmoSpecs[kind]=tables.views[view].map(geo=>{
      const key=kind+'_'+geo.handle;
      env.frameGizmoGeometry[key]=geo;
      return [key,geo.hex,geo.handle];
    });
  }
  for(const name of ['cameraRayInput','cameraRay','gizmoPart','framePointInTriangle','gizmoHit','hideGizmo'])env[name]=compile(extractFunction(source,name),env);
  const resolver=compile(extractFunction(source,'singleSelectedControl'),env);
  env.FrameWasmCore=globalThis.frameWasm;
  env.singleSelectedControl=()=>{stats.queryCalls++;const value=resolver();stats.queryEvents.push({view:env.viewIndex,camera:cameraId,value});return value;};
  function snapshot(){return plain({states:[...env.gizmoViewStates].sort(([a],[b])=>a-b).map(([i,state])=>[i,state]),svgs:[...env.gizmoViews].sort(([a],[b])=>a-b).map(([i,svg])=>[i,normalizedElement(svg)]),handles:normalizedElement(handles),restored:{viewIndex:env.viewIndex,camera:env.captureCamera(),canvas:env.canvas.fixtureName,lastView:env.lastGizmoState?.view??null,gizmoSvg:env.gizmoSvg?.id??null}});}
  return {env,stats,configuration,draw:compile(extractFunction(source,'drawGizmo'),env),snapshot,resetQueries(){stats.queryCalls=0;stats.segmentEnumerations=0;stats.segmentKeys=0;stats.queryEvents=[];},setStates(next){configuration.states={...next};}};
}

function gizmoRegressionChecks(originalSource,currentSource){
  const results=[],pairs=[];
  function pair(name,options){const original=makeFixture(originalSource,options),proposal=makeFixture(currentSource,options);pairs.push({name,original,proposal});return {original,proposal};}
  function compare(name,original,proposal,{maxQueries,flashRoundoff=false}={}){
    original.draw();proposal.draw();assertSnapshot(proposal.snapshot(),original.snapshot(),name,flashRoundoff);
    assert.ok(proposal.stats.queryEvents.every(e=>e.view===e.camera),name+' queried after per-view camera restoration');
    const byView=Object.fromEntries([...new Set(proposal.stats.queryEvents.map(e=>e.view))].map(view=>[view,proposal.stats.queryEvents.filter(e=>e.view===view).length]));
    assert.ok(Object.values(byView).every(count=>count<=1),name+' bounded one query per eligible view');if(maxQueries!==undefined)assert.equal(proposal.stats.queryCalls,maxQueries,name+' query count');
    results.push({name,pass:true,originalQueries:original.stats.queryCalls,proposalQueries:proposal.stats.queryCalls,queriesByView:byView,originalSegmentKeys:original.stats.segmentKeys,proposalSegmentKeys:proposal.stats.segmentKeys,shapeCounts:[...proposal.env.gizmoViewStates].map(([view,state])=>[view,state.shapes.length])});
  }
  const mixed={views:[0,1,2],active:1,states:{0:{kind:'plugin',single:true},1:{kind:'plugin',single:false},2:{kind:'motion',count:1}}};
  const main=pair('per-view plugin/motion differs after camera restoration',mixed);compare('per-view plugin/motion differs after camera restoration',main.original,main.proposal,{maxQueries:3});
  assert.equal(main.original.stats.queryCalls,48,'Original actual function repeatedly queries16times per3Dview');assert.equal(main.proposal.stats.queryCalls,3);
  const shapeParts=i=>main.proposal.env.gizmoViewStates.get(i).shapes.map(shape=>shape.part);
  assert.ok(shapeParts(0).every(part=>!part.startsWith('scale')&&!part.startsWith('rotate')&&part!=='screenRotate'));assert.ok(shapeParts(1).some(part=>part.startsWith('scale')));assert.ok(shapeParts(1).some(part=>part.startsWith('rotate')));

  // Cache branch executes actual signature equality path without rebuilding.
  const before=main.proposal.stats.elements;main.original.resetQueries();main.proposal.resetQueries();compare('unchanged signature uses existing DOM/state cache',main.original,main.proposal,{maxQueries:3});assert.equal(main.proposal.stats.elements,before);
  const oldSignature=main.proposal.env.gizmoViewStates.get(0).signature;
  const changed={...mixed.states,0:{kind:'plugin',single:false}};main.original.setStates(changed);main.proposal.setStates(changed);main.original.resetQueries();main.proposal.resetQueries();compare('next draw observes changed control; no persistent classification cache',main.original,main.proposal,{maxQueries:3});assert.notEqual(main.proposal.env.gizmoViewStates.get(0).signature,oldSignature);assert.ok(shapeParts(0).some(part=>part.startsWith('scale')));

  const large=pair('large actual spline resolver scan bounded once per visible view',{views:[0,1,2],active:1,largeSegments:8192,states:{0:{kind:'spline'},1:{kind:'spline'},2:{kind:'spline'}}});compare('large actual spline resolver scan bounded once per visible view',large.original,large.proposal,{maxQueries:3});assert.equal(large.original.stats.segmentKeys,48*8192);assert.equal(large.proposal.stats.segmentKeys,0,'the incident index avoids enumerating unrelated segments');
  const quad=pair('quad views retain tangent/free-handle/wide-box semantics',{views:[0,1,2,3],active:2,kinds:{1:1,2:2,3:3},states:{0:{kind:'spline'},1:{kind:'tangent'},2:{kind:'free-handle'},3:{kind:'wide-box'}}});compare('quad views retain tangent/free-handle/wide-box semantics',quad.original,quad.proposal,{maxQueries:4});assert.ok(quad.proposal.env.gizmoViewStates.get(1).shapes.some(shape=>shape.part.startsWith('rotate')));assert.ok(quad.proposal.env.gizmoViewStates.get(2).shapes.some(shape=>shape.part.startsWith('scale')));
  for(const item of [quad.original,quad.proposal]){item.resetQueries();item.env.coordinateMode='object';}
  compare('orthographic object handles use the camera ray',quad.original,quad.proposal);
  for(const item of [quad.original,quad.proposal]){
    item.resetQueries();
    item.env.gizmoSession={kind:'move',signsPerView:new Map([[1,[-1,1,-1]]])};
    item.env.panX+=5;
  }
  compare('active gesture freezes only its own view',quad.original,quad.proposal);
  assert.deepEqual(quad.proposal.env.gizmoViewStates.get(1).signs,[-1,1,-1]);
  const pivot=pair('pivot editing retains rotation and hides scale',{views:[0,1],active:0,pivotEditing:true,rotateFeedback:true,states:{0:{kind:'plugin',single:true},1:{kind:'motion',count:1}}});compare('pivot editing retains rotation and hides scale',pivot.original,pivot.proposal,{maxQueries:2});for(const state of pivot.proposal.env.gizmoViewStates.values()){assert.ok(state.shapes.every(shape=>!shape.part.startsWith('scale')));assert.ok(state.shapes.some(shape=>shape.part.startsWith('rotate')));}
  const flash=pair('object bounds flash SVG survives unchanged rendering',{views:[0],active:0,flash:true,states:{0:{kind:'plugin',single:false}}});compare('object bounds flash SVG survives unchanged rendering',flash.original,flash.proposal,{maxQueries:1,flashRoundoff:true});assert.ok(flash.proposal.env.gizmoViews.get(0).querySelector('.frame-bounds-flash'));
  const displaced=flash.proposal.snapshot(),findFlash=v=>v&&typeof v==='object'?(v.classes?.includes('frame-bounds-flash')?v:Object.values(v).map(findFlash).find(Boolean)):null,shifted=findFlash(displaced);shifted.attrs.d=shifted.attrs.d.replace(/-?\d+(?:\.\d+)?/,v=>String(Number(v)+1e-6));assert.throws(()=>assertSnapshot(displaced,flash.original.snapshot(),'displaced flash',true),/flash geometric equality/);results.push({name:'negative control rejects genuine flash displacement despite roundoff tolerance',pass:true});
  const hidden=pair('invisible detached and invalid-unit views skip classification',{views:[0,1,2,3],active:0});for(const item of [hidden.original,hidden.proposal]){item.configuration.invisible.add(1);item.configuration.detached.add(2);item.configuration.invalidUnit.add(3);}compare('invisible detached and invalid-unit views skip classification',hidden.original,hidden.proposal,{maxQueries:1});assert.deepEqual(hidden.proposal.stats.queryEvents.map(e=>e.view),[0]);
  {const behind=makeFixture(currentSource,{views:[0],active:0,flash:true,states:{0:{kind:'plugin',single:false}}});behind.configuration.invalidUnit.add(0);behind.env.boundsFlashUntil=Infinity;behind.env.performance={now:()=>5000};behind.env.nodeBounds=()=>({min:[-20,-20,-20],max:[20,20,20]});behind.draw();assert.equal(behind.env.boundsFlashUntil,5350);const svg=behind.env.gizmoViews.get(0),p=svg.querySelector('.frame-bounds-flash');assert.equal(svg.style.display,'block');assert.ok(p&&p.getAttribute('d'));results.push({name:'pending flash renders when gizmo pivot is behind camera',pass:true});}
  for(const [name,mutate]of [['no frame',fixture=>{fixture.configuration.frame=false;}],['handles hidden',fixture=>{fixture.configuration.hidden=true;}],['polygon loop mode',fixture=>{fixture.configuration.mode='loop';}]]){
    const fixture=pair(name,{views:[0,1],active:0});fixture.original.draw();fixture.proposal.draw();for(const item of [fixture.original,fixture.proposal]){item.resetQueries();mutate(item);}compare(name,fixture.original,fixture.proposal,{maxQueries:0});assert.equal(fixture.proposal.env.gizmoViewStates.size,0);assert.equal(fixture.proposal.env.lastGizmoState,null);assert.ok([...fixture.proposal.env.gizmoViews.values()].every(svg=>svg.children.length===0&&svg.style.display==='none'));
  }
  // Execute two intentionally wrong placement variants in memory. Semantic
  // output comparisons must catch them even when whole-frame query count is low.
  const actualDraft=extractFunction(currentSource,'drawGizmo'),declaration='const singleControl=singleSelectedControl();';assert.equal(countCode(actualDraft,declaration),1);
  const without=replaceCode(actualDraft,declaration,'');
  const wrongWhole=replaceCode(without,'try{for(const i of frameViewSections.keys())','const singleControl=singleSelectedControl();try{for(const i of frameViewSections.keys())');
  const wrongCamera=replaceCode(without,'viewIndex=i;restoreCamera','viewIndex=i;const singleControl=singleSelectedControl();restoreCamera');
  const reference=makeFixture(originalSource,mixed);reference.draw();
  for(const [name,mutant]of [['outside visible-view loop',wrongWhole],['before per-view restoreCamera',wrongCamera]]){assert.notEqual(mutant,without);const bad=makeFixture(currentSource,mixed);bad.draw=compile(mutant,bad.env);bad.draw();assert.notDeepEqual(bad.snapshot(),reference.snapshot(),name+' must change semantic output');results.push({name:'negative control catches hoist '+name,pass:true,queries:bad.stats.queryCalls});}
  return {pass:true,diagnosticOnly:true,sourceFunctionsExecuted:['drawGizmo','singleSelectedControl','gizmoPart','gizmoHit','framePointInTriangle','hideGizmo','gizmoCanonicalTables'],comparisons:'Exact normalized SVG DOM, parts/handles/points/triangles/signatures, cache state and restored camera/view/canvas; fully visible flash path permits only 1e-10px arithmetic roundoff',checks:results,largeWork:{segmentCountPerQuery:8192,originalKeysVisited:large.original.stats.segmentKeys,proposalKeysVisited:large.proposal.stats.segmentKeys,queryReduction:16},browserLaunches:0,GPUlaunches:0,networkRequests:0,OSProcessAPIs:0,repositoryEdits:0};
}
  return {gizmoRegressionChecks};
})(extractFunction);
export {gizmoRegressionChecks};

// Morph preview work
const {morphPreviewWorkChecks} = (() => {
  // Portable shared-suite CPU checks; no top-level IO or test execution.


const section=(html,start,end)=>extractBetween(html,start,end);
const line=(html,start)=>extractStatement(html,start);
const tag=(mode='Solve',poses=[{id:'pose'}],extra={})=>({kind:'morph',params:{mode},poses,...extra});
const owner=(morph=null)=>({id:'owner',tags:morph?[morph]:[]});
function fixture(html,{nodes=[],sourceMap=new Map(),solveHook=null}={}){
  const state={nodes,sourceMap,solveHook,solves:[],errors:[]};
  const factory=Function('state',`
    const nodes=state.nodes,FrameSpline={sourceNode:n=>state.sourceMap.get(n)||null};
    ${line(html,'const tagOf=n=>')}
    let queue=Promise.resolve(),ikTask=null;const pendingIK=new Map();
    const fileOperationError=e=>state.errors.push(e);
    async function solve(owner,options){state.solves.push({owner,options});if(state.solveHook)await state.solveHook(owner,options);}
    ${section(html,'  function previewEdit(','  function afterEdit(')}
    return {call:previewEdit,pending:()=>[...pendingIK],flush:async()=>{while(ikTask){await queue;await Promise.resolve();}},state};
  `);
  return factory(state);
}
function splinePreview(html,n,native,selectionKeys){
  const state={n,native,selectionKeys,pointsCalls:0,componentCalls:0,fallback:0,refresh:0,request:0};
  const run=Function('state',`
    const add=(a,b)=>a.map((v,i)=>v+b[i]);
    ${section(html,'  function points(data) {','  function put(data, p) {')}
    const cells=()=>[];
    ${section(html,'  function componentEdges(data,keys)','  function sourceNode(')}
    const FrameSpline={componentVertices:(...args)=>{state.componentCalls++;return componentVertices(...args);}},
      FrameMorph={previewEdit:(...args)=>state.native.call(...args)},
      FrameMorphMath={points:data=>{state.pointsCalls++;return points(data);}},
      selection=()=>state.selectionKeys,liveVersions=new WeakMap(),liveChanges=new WeakMap(),states=new Map(),node=()=>null,patchOwner=()=>null,
      window={frameEngine:{previewSplineData:()=>state.fallback++}},previewIncidentCells=()=>false,refresh=()=>state.refresh++,request=()=>state.request++;
    ${section(html,'  function preview(n,segments,vertices=[])','  function tangentBase(')}
    preview(state.n,new Set(['edge']),new Set(['a']));return state;
  `);
  return run(state);
}
const cage=()=>({vertices:{a:[1,2,3],b:[4,5,6]},segments:{edge:{a:'a',b:'b',ha:[1,0,0],hb:[-1,0,0]}},freeHandles:{a:{in:[0,1,0],out:[0,-1,0]}}});
function polygonCaller(html,native,n,keys=['0','other']){
  const call=findCode(html,'FrameMorph.previewEdit(t.morph.n,');assert(call);
  const ifs=[...html.slice(0,call.start).matchAll(/if\s*\(\s*t\s*\.\s*morph\s*\)\s*\{/g)],start=ifs.at(-1)?.index??-1,endHit=findCode(html,'new Float32Array(data)',call.end);assert(start>=0&&endHit);
  const branch=html.slice(start,endHit.start),state={native,n,keys,pointCalls:0};
  Function('state',`
    const FrameMorph={previewEdit:(...args)=>state.native.call(...args)},FM={point:(matrix,p)=>{state.pointCalls++;return p.map((v,i)=>v+matrix[i]);}};
    const localMatrix=[10,20,30];for(const t of [{morph:{n:state.n,keys:state.keys,points:new Map([['0',[1,2,3]],['other',[4,5,6]]])}}]){${branch}}
  `)(state);
  return state;
}

async function morphPreviewWorkChecks(currentHTML,legacyHTML){
 const draft=currentHTML,original=legacyHTML,tests=[],workcounts={};
 async function test(name,fn){await fn();tests.push({name,pass:true});}
await test('No Morph owner rejects before reader execution, pending work or errors',async()=>{
  const n=owner(),f=fixture(draft,{nodes:[n]});let reads=0;assert.equal(f.call(n,()=>{reads++;throw Error('must not read');}),false);await f.flush();assert.equal(reads,0);assert.equal(f.pending().length,0);assert.equal(f.state.solves.length,0);assert.equal(f.state.errors.length,0);
});
await test('Modelling, Edit and Solve with empty poses reject without reader',()=>{
  for(const t of [tag('Modelling'),tag('Edit'),tag('Solve',[])]){const n=owner(t),f=fixture(draft,{nodes:[n]});assert.equal(f.call(n,()=>{throw Error('rejected reader executed');}),false);assert.equal(f.pending().length,0);}
});
await test('Parent patch Morph resolves through original ownerOf and source relationship',async()=>{
  const n={id:'source',tags:[]},parent=owner(tag()),f=fixture(draft,{nodes:[n,parent],sourceMap:new Map([[parent,n]])});let reads=0;
  assert(f.call(n,()=>{reads++;return {keys:['a'],observed:{a:[1,2,3]}};}));assert.equal(reads,1);assert.equal(f.pending()[0][0],parent);await f.flush();assert.equal(f.state.solves[0].owner,parent);
});
await test('Admitted reader runs synchronously once before queue, preserving call-time snapshot',async()=>{
  const n=owner(tag()),f=fixture(draft,{nodes:[n]}),position=[1,2,3];let reads=0;
  assert(f.call(n,()=>{reads++;assert.equal(f.state.solves.length,0);return {keys:['a'],observed:{a:position.slice()}};}));assert.equal(reads,1);position[0]=99;await f.flush();assert.deepEqual(f.state.solves[0].options.observed.a,[1,2,3]);assert.equal(reads,1);
});
await test('Polygon logical IDs map keys and observations; unknown keys remain unchanged',async()=>{
  const n=owner(tag('Solve',[{}],{domain:'polygon',vertexIds:['logical-a','logical-b']})),f=fixture(draft,{nodes:[n]}),raw={keys:['0','1','other'],observed:{0:[1,2,3],1:[4,5,6],other:[7,8,9]}};
  assert(f.call(n,()=>raw));await f.flush();assert.deepEqual(f.state.solves[0].options,{keys:['logical-a','logical-b','other'],observed:{'logical-a':[1,2,3],'logical-b':[4,5,6],other:[7,8,9]}});assert.deepEqual(raw.keys,['0','1','other']);assert.equal(raw.observed['logical-a'],undefined);
});
await test('Latest pending observation coalesces per owner while distinct owners remain independent',async()=>{
  const a=owner(tag()),b={...owner(tag()),id:'b'},f=fixture(draft,{nodes:[a,b]});let reads=0;
  for(const [n,v]of [[a,1],[b,2],[a,3]])assert(f.call(n,()=>{reads++;return {keys:['a'],observed:{a:[v,0,0]}};}));assert.equal(reads,3);assert.equal(f.pending().length,2);await f.flush();assert.deepEqual(f.state.solves.map(s=>[s.owner.id,s.options.observed.a[0]]),[['owner',3],['b',2]]);
});
await test('Moves accepted during an in-flight solve are drained with latest synchronous snapshot',async()=>{
  const n=owner(tag());let unblock,started;const ready=new Promise(r=>started=r),gate=new Promise(r=>unblock=r);let solves=0;
  const f=fixture(draft,{nodes:[n],solveHook:async()=>{if(++solves===1){started();await gate;}}});f.call(n,()=>({keys:['a'],observed:{a:[1,0,0]}}));await ready;f.call(n,()=>({keys:['a'],observed:{a:[2,0,0]}}));f.call(n,()=>({keys:['a'],observed:{a:[3,0,0]}}));unblock();await f.flush();assert.deepEqual(f.state.solves.map(s=>s.options.observed.a[0]),[1,3]);
});
await test('Reader errors preserve identity, do not enqueue work and allow next valid preview',async()=>{
  const n=owner(tag()),f=fixture(draft,{nodes:[n]}),expected=Error('reader failed');assert.throws(()=>f.call(n,()=>{throw expected;}),e=>e===expected);assert.equal(f.pending().length,0);assert.equal(f.state.errors.length,0);assert(f.call(n,()=>({keys:['a'],observed:{a:[4,0,0]}})));await f.flush();assert.equal(f.state.solves.length,1);
});
await test('Solve failure retains existing error reporting and later previews can restart',async()=>{
  const n=owner(tag()),expected=Error('solve failed');let attempt=0;const f=fixture(draft,{nodes:[n],solveHook:()=>{if(++attempt===1)throw expected;}});f.call(n,()=>({keys:['a'],observed:{a:[1,0,0]}}));await f.flush();assert.equal(f.state.errors[0],expected);f.call(n,()=>({keys:['a'],observed:{a:[2,0,0]}}));await f.flush();assert.equal(f.state.solves.length,2);
});
await test('Actual spline caller avoids all rejected Morph map/key construction; old source negative control does not',async()=>{
  const n={...owner(),splineData:cage()},f=fixture(draft,{nodes:[n]}),before=fixture(original,{nodes:[n]}),keys=new Set(['a','h:edge:ha','free:a:in']);
  const next=splinePreview(draft,n,f,keys),old=splinePreview(original,n,before,keys);workcounts.rejectedSpline={current:{pointMaps:next.pointsCalls,componentPlans:next.componentCalls},legacy:{pointMaps:old.pointsCalls,componentPlans:old.componentCalls}};assert.equal(next.pointsCalls,0);assert.equal(next.componentCalls,0);assert.equal(old.pointsCalls,1);assert.equal(old.componentCalls,1);assert.equal(next.fallback,old.fallback);assert.equal(next.refresh,old.refresh);assert.equal(next.request,old.request);await f.flush();assert.equal(f.state.solves.length,0);
});
await test('Actual admitted spline reader keeps original selected vertex/handle/free-handle keys and full points',async()=>{
  const n={...owner(tag()),splineData:cage()},f=fixture(draft,{nodes:[n]}),before=fixture(original,{nodes:[n]}),keys=new Set(['edge','h:edge:ha','free:a:in']);
  const next=splinePreview(draft,n,f,keys),old=splinePreview(original,n,before,keys);assert.equal(next.pointsCalls,1);assert.equal(next.componentCalls,1);assert.equal(next.fallback,0);await f.flush();await before.flush();assert.deepEqual(f.state.solves[0].options,before.state.solves[0].options);assert.deepEqual(f.state.solves[0].options.keys,['a','b','h:edge:ha','f:a:in']);assert.equal(old.fallback,0);
});
await test('Actual polygon transform caller constructs no transformed map before rejection',async()=>{
  const n=owner(tag('Edit',[{}],{domain:'polygon',vertexIds:['logical-a']})),f=fixture(draft,{nodes:[n]});const next=polygonCaller(draft,f,n);workcounts.rejectedPolygon={transformedPoints:next.pointCalls};assert.equal(next.pointCalls,0);await f.flush();assert.equal(f.state.solves.length,0);
});
await test('Actual polygon transform reader remains synchronous and preserves native logical-ID output',async()=>{
  const n=owner(tag('Solve',[{}],{domain:'polygon',vertexIds:['logical-a']})),f=fixture(draft,{nodes:[n]}),before=fixture(original,{nodes:[n]});const next=polygonCaller(draft,f,n),old=polygonCaller(original,before,n);assert.equal(next.pointCalls,2);assert.equal(old.pointCalls,2);await f.flush();await before.flush();assert.deepEqual(f.state.solves[0].options,before.state.solves[0].options);assert.deepEqual(f.state.solves[0].options.observed,{'logical-a':[11,22,33],other:[14,25,36]});
});

 return {pass:true,checks:tests,workcounts};
}
  return {morphPreviewWorkChecks};
})();
export {morphPreviewWorkChecks};

// Live preview work
function replaceBlock(html,start,next,replacement){
  const a=findCode(html,start),b=a?findCode(html,next,a.end):null;
  if(!a||!b||findCode(html,start,a.end))throw Error('Native source region missing or ambiguous: '+start);
  return html.slice(0,a.start)+replacement+html.slice(b.start);
}
function reconstructLegacySource(current,morph,gizmo){
  if(!morph.sourceIndexSHA256||morph.sourceIndexSHA256!==gizmo.sourceIndexSHA256)throw Error('Legacy source provenance mismatch');
  let legacy=replaceBlock(current,'function previewEdit(','function afterEdit(',morph.previewEdit+'\n  ');
  legacy=replaceBlock(legacy,'function preview(n,segments,vertices=[])','function tangentBase(',morph.splinePreview+'\n  ');
  const needle='FrameMorph.previewEdit(t.morph.n,',call=findCode(legacy,needle);
  if(!call||findCode(legacy,needle,call.end))throw Error('Native polygon Morph caller missing or ambiguous');
  const beforeCall=legacy.slice(0,call.start),ifs=[...beforeCall.matchAll(/if\s*\(\s*t\s*\.\s*morph\s*\)\s*\{/g)],start=ifs.at(-1)?.index??-1,endHit=findCode(legacy,'new Float32Array(data)',call.end);
  if(start<0||!endHit)throw Error('Native polygon Morph caller missing or ambiguous');
  legacy=legacy.slice(0,start)+morph.polygonTransformBranch+legacy.slice(endHit.start);
  // Compare query work with the current appearance policy on both sides. The
  // immutable fixture retains its historical opacity; no old proof is relabelled.
  const oldOpacity="name==='P'?'.6':name==='SR'?'.55':'.5'",sharedOpacity="name==='P'?frameGizmoOpacity.plane:name==='SR'?frameGizmoOpacity.rotation:frameGizmoOpacity.normal";
  if(gizmo.drawGizmo.split(oldOpacity).length!==2)throw Error('Legacy gizmo opacity anchor missing or ambiguous');
  legacy=replaceBlock(legacy,'function singleSelectedControl(','function gizmoPart(',gizmo.singleSelectedControl+'\n    ');
  return replaceBlock(legacy,'function drawGizmo(','function pointerWorld(',gizmo.drawGizmo.replace(oldOpacity,sharedOpacity)+'\n    ');
}
async function livePreviewWorkChecks(){
  const [html,morphText,gizmoText]=await Promise.all([
    readFile(new URL('../index.html',import.meta.url),'utf8'),
    readFile(new URL('./fixtures/morph-preview-legacy.json',import.meta.url),'utf8'),
    readFile(new URL('./fixtures/gizmo-query-legacy.json',import.meta.url),'utf8'),
  ]);
  const legacy=reconstructLegacySource(html,JSON.parse(morphText),JSON.parse(gizmoText));
  const morph=await morphPreviewWorkChecks(html,legacy),gizmo=await gizmoRegressionChecks(legacy,html);
  return {pass:morph.pass&&gizmo.pass,checks:[...morph.checks,...gizmo.checks],indexSHA256:createHash('sha256').update(html).digest('hex'),workcounts:{morph:morph.workcounts,gizmo:gizmo.workcounts??gizmo.largeWork}};
}
export {reconstructLegacySource, livePreviewWorkChecks};

export const viewportGizmoCpuStages = [
  {id: "numericDisplayCPU", run: numericDisplayChecks},
  {id: "pointerReturnCPU", run: async () => { const src = await readFile(new URL('../index.html', import.meta.url), 'utf8'); const r = pointerReturnChecks(src); r.negativeControls = pointerReturnNegatives(src); return r; }},
  {id: "selectionGizmoState", run: selectionGizmoStateChecks},
  {id: "selectionBoundsFlashCPU", run: selectionBoundsFlashChecks},
  {id: "objectMarqueeCPU", run: objectMarqueeChecks},
  {id: "viewportPointerPriority", run: async () => { const src = await readFile(new URL('../index.html', import.meta.url), 'utf8'); const checks = pointerPriorityChecks(src); const neg = pointerPriorityNegatives(src); return {pass: true, checks, negativeControls: neg}; }},
  {id: "viewportConnectedRouting", run: viewportConnectedRoutingChecks},
  {id: "livePreviewWorkCPU", run: livePreviewWorkChecks},
];

export const viewportGizmoCpuChecks = (options = {}) => runCPUSuite("viewport-gizmo-cpu", viewportGizmoCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("viewport-gizmo-cpu", viewportGizmoCpuStages, {cli: true, reportFile: "viewport-gizmo-cpu.json"}));
}

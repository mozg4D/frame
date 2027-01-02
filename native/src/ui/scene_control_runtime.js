// Canonical shared Scene Control runtime for both WebView2 (native/cmake/pack_programs.py)
// and the PWA editor (index.html via tools/sync-scene-control.mjs).
// Edit this file, then run: node tools/sync-scene-control.mjs --write

// === SECTION: copy-json ===
function frameCopyJson(input, error, {immutable=false, invalidKey, job=null}={}) {
   const seen=new Set(), checked=new Set(), stack=[];
   function copy(v) {
     if (job) job.bytes += typeof v==='string' ? 24+2*v.length : typeof v==='object' && v ? 64 : 8;
     if (v===null || typeof v==='boolean') return v;
     if (typeof v==='number') {
       if (!Number.isFinite(v)) error('Value requires finite numbers');
       return v;
     }
     if (typeof v==='string') {
       if (invalidKey && !v.isWellFormed()) error('Value requires well-formed Unicode');
       return v;
     }
     if (!v || typeof v!=='object' || seen.has(v)) error('Value requires acyclic JSON');
     const array=Array.isArray(v),proto=Object.getPrototypeOf(v);
     if (!array && proto!==Object.prototype && proto!==null) error('Value requires plain JSON objects');
     const out=array?[]:{}, names=Reflect.ownKeys(v);
     // Observe each sibling once before descending into caller-owned objects.
     const descriptors=names.map(key=>Object.getOwnPropertyDescriptor(v,key));
     const length=array?descriptors[names.lastIndexOf('length')]?.value:0;
     if (array && (!Number.isInteger(length)||names.length!==length+1)) error('Sparse array');
     seen.add(v);
     stack.push({v,array,out,names,descriptors,length,i:0});
     return out;
   }
   const value=copy(input);
   while (stack.length) {
     const row=stack.at(-1);
     if (row.i===row.names.length) {
       seen.delete(row.v);
       if (immutable) Object.freeze(row.out);
       stack.pop();
       continue;
     }
     const key=row.names[row.i],d=row.descriptors[row.i++];
     if (typeof key!=='string') error('Invalid JSON key');
     if (job && !row.array) job.bytes += 32+2*key.length;
     if (row.array) {
       if (key==='length') continue;
       if (!/^(0|[1-9][0-9]*)$/.test(key) || Number(key)>=row.length) error('Invalid JSON key');
     } else if (!checked.has(key)) {
       const unsafe=invalidKey ? invalidKey(key) : key==='__proto__'||key==='prototype'||key==='constructor';
       if (unsafe) error('Invalid JSON key');
       checked.add(key);
     }
     if (!d || !Object.hasOwn(d,'value') || !d.enumerable)
       error('JSON accessors and hidden properties are unsupported');
     row.out[key]=copy(d.value);
   }
   return value;
 }
// === END SECTION: copy-json ===

// === SECTION: control-command ===
function runControlCommand(control,op,{action,id,enabled,...patch}){
  // Both hosts dispatch only after the command bus validates the request.
  if(op==='panel'){
    if(Object.keys(patch).length)control.update(id,patch);
    if(!action||action==='inspect')return control.inspect(id);
    if(action==='close'){const result=control.close(id);return id===undefined?control.inspect():result;}
    return control.open(id);
  }
  if(!action||action==='list')return {fullscreen:control.inspect().fullscreen,surfaces:control.list()};
  if(action==='fullscreen')return control.fullscreen(enabled);
  if(action==='inspect')return control.inspect(id);
  if(action==='open'||action==='focus'||action==='close')return control[action](id);
  if(action==='remove')return {id,removed:control.remove(id)};
  if(action==='update')return control.update(id,patch);
}
// === END SECTION: control-command ===

// === SECTION: control-surfaces ===
function createControlSurfaces({open,focus,close,update,remove,snapshotOf,attach,validateSurface,computeOverlayRect,
   readDefaultMode,isInline,onRangeActive,onControlSettled,onNavigationClaim}){
  // Promise continuations can enqueue dependent transforms. A posted
  // task closes that reply turn after the microtasks, without a timer.
  let active=null,serial=0,turn=0,request=0,channel;
  function finishInput(){
   if(active?.deferred)onControlSettled(0,active.serial);
   if(active){active.key.issue=null;onRangeActive?.(false);}
   active=null;
  }
  function replyTurn(a,ticket=0){
   if(a!==active||(!a.released&&!ticket))return;
   if(a.released)a.issuing=true;
   if(!channel){
    channel=new MessageChannel();
    channel.port1.onmessage=({data})=>{
     if(!active)return;
     if(data>0){
      if(!active.released)onControlSettled(data);
      return;
     }
     if(-data!==turn)return;
     active.issuing=false;
     if(!active.pending)finishInput();
    };
   }
   channel.port2.postMessage(a.released?-++turn:ticket);
  }
  function observeRange(root,key){
   if(!key)return;
   function event(e){
    const element=e.target;
    if(element?.type!=='range')return;
    const start=e.type==='pointerdown'||e.type==='input';
    if(e.type==='pointerdown'||active?.element!==element||(e.type==='input'&&active.released)){
     if(!start&&e.type!=='change')return;
     finishInput();
     key.issue=issue;
     active={root,element,key,serial:++serial,pending:0,issuing:true,released:false};
     onRangeActive?.(true,active.serial);
    }
    if(!start){active.released=true;replyTurn(active);}
   }
   const events=['pointerdown','input','change','pointerup','pointercancel','lostpointercapture','blur'];
   for(const type of events)root.addEventListener(type,event,true);
   return ()=>{
    for(const type of events)root.removeEventListener(type,event,true);
    if(active?.root===root)finishInput();
   };
  }
  function issue(submit){
   const a=active;
   if(!a?.issuing)return submit();
   ++a.pending;
   const hold=onControlSettled?(a.released?-1:++request):0;
   const resolved=()=>{--a.pending;replyTurn(a,hold);};
   if(hold)a.deferred=true;
   try{
    const result=submit(a.serial,hold);
    Promise.resolve(result).then(resolved,resolved);
    return result;
   }catch(e){resolved();throw e;}
  }
  const entries=new Map();
  let seq=0;
  const makeDefaultConfig=()=>({
    anchor: 'top-left',
    x: 16,
    y: 16,
    right: null,
    bottom: null,
    width: 360,
    height: 480,
    minWidth: null,
    minHeight: null,
    maxWidth: null,
    maxHeight: null,
    zIndex: 50,
    visible: true,
    title: 'Scene Control | Frame',
    resizable: true,
    background: '#202020'
  });
  function validateOpts(raw,isPatch=false){
   if(raw===undefined||raw===null)return {};
   if(typeof raw!=='object'||Array.isArray(raw))throw TypeError('Scene Control surface options must be an object');
   const known=['id','defaultNavigation','mode','anchor','x','y','right','bottom','width','height','minWidth','minHeight','maxWidth','maxHeight','zIndex','visible','resizable','title','background'];
   const filtered={};
   for(const k of known){
    if(k in raw&&raw[k]!==undefined){
     const v=raw[k],t=typeof v;
     // The WebView2 scalar boundary maps nonfinite numbers to null (which means auto).
     if(t==='function'||t==='symbol'||t==='bigint'||(v!==null&&t==='object')||(t==='number'&&!Number.isFinite(v)))
      throw TypeError('Invalid Scene Control surface option: '+k);
     filtered[k]=v;
    }
   }
   try{return validateSurface(filtered,isPatch);}
   catch(e){throw TypeError(e?.message||'Invalid Scene Control surface options');}
  }
  function surfaceSnapshot(entry,rMode,isOpen,computedRect){
   return {
    id:entry.id,mode:entry.mode,resolvedMode:rMode,open:isOpen,visible:entry.visible,
    anchor:entry.anchor,x:entry.x,y:entry.y,right:entry.right,bottom:entry.bottom,
    width:entry.width,height:entry.height,minWidth:entry.minWidth,minHeight:entry.minHeight,maxWidth:entry.maxWidth,maxHeight:entry.maxHeight,
    zIndex:entry.zIndex??(50+entry.order),title:entry.title,resizable:entry.resizable,background:entry.background,
    defaultNavigation:entry.defaultNavigation,computedRect
   };
  }
  function register(mount,options={},programKey){
   if(typeof mount!=='function')throw TypeError('Scene Control register expects a function receiving {window,document,root,host}.');
   const opts=validateOpts(options,false);
   const id=opts.id||('surface-'+(++seq));
   if(entries.has(id))throw Error('Scene Control surface id already exists: '+id);
   const order=++seq;
   const entry={
    id,order,mount,programKey,
    mode:opts.mode||'auto',
    anchor:opts.anchor||'top-left',
    x:opts.x??null,y:opts.y??null,right:opts.right??null,bottom:opts.bottom??null,
    width:opts.width??'auto',height:opts.height??'auto',
    minWidth:opts.minWidth??null,minHeight:opts.minHeight??null,maxWidth:opts.maxWidth??null,maxHeight:opts.maxHeight??null,
    zIndex:opts.zIndex??null,
    visible:opts.visible!==undefined?opts.visible:true,
    title:opts.title||'Scene Control | Frame',
    resizable:opts.resizable!==undefined?opts.resizable:true,
    background:opts.background||'#202020',
    defaultNavigation:opts.defaultNavigation!==undefined?opts.defaultNavigation:true,
    opened:false,closedByUser:false,overlayEl:null,observer:null,win:null,winDoc:null,slot:null,autoW:0,autoH:0,computedRect:null,handle:null
   };
   let live=true;
   const unregister=()=>{if(!live)return;live=false;if(entries.get(id)===entry)remove(id);};
   const handle=Object.assign(unregister,{
    id,
    update:patch=>update(id,patch),
    open:()=>open(id),
    focus:()=>focus(id),
    close:()=>close(id),
    show:()=>update(id,{visible:true}),
    hide:()=>update(id,{visible:false}),
    inspect:()=>entries.get(id)===entry?snapshotOf(entry):null,
    dispose:unregister
   });
   entry.handle=handle;
   entries.set(id,entry);
   attach(entry);
   return handle;
  }
  function list(){return Array.from(entries.values(),snapshotOf);}
  const defaultMounted=new Map();
  let navigationOwners=0;
  const report=error=>console.error('Scene Control panel failed',error);
  const allowsNavigation=()=>navigationOwners===0;
  function effectiveDefaultOverlay(){
   const mode=readDefaultMode();
   return mode==='overlay'||(mode==='auto'&&isInline());
  }
  function resolvedModeOf(entry){
   return entry.mode==='auto'?(effectiveDefaultOverlay()?'overlay':'window'):entry.mode;
  }
  function syncSlotNav(slot,owns){
   if(!slot||slot.ownsNavigation===!!owns)return;
   slot.ownsNavigation=!!owns;
   if(!owns)--navigationOwners;
   else if(++navigationOwners===1)onNavigationClaim?.();
  }
  function releaseSlot(slot){
   if(!slot?.live)return;
   slot.live=false;
   syncSlotNav(slot,false);
   slot.stopInput?.();
   try{slot.dispose?.();}catch(error){report(error);}
   try{slot.root?.remove?.();}catch{}
  }
  function invokeMount(entry,win,doc,root,ownsNav){
   const slot={root,live:true,dispose:null,ownsNavigation:false,stopInput:observeRange(root,entry.programKey)};
   syncSlotNav(slot,ownsNav);
   const failed=error=>{
    if(slot.live){root.textContent=error?.message||String(error);root.setAttribute('role','alert');}
    report(error);
   };
   try{
    const result=entry.mount({window:win,document:doc,root,host:window,surface:entry.handle});
    Promise.resolve(result).then(dispose=>{
     if(typeof dispose!=='function')return;
     if(slot.live)slot.dispose=dispose;
     else try{dispose();}catch(error){report(error);}
    },failed);
   }catch(error){failed(error);}
   return slot;
  }
  function autoEntries(){const list=[];for(const e of entries.values())if(e.mode==='auto')list.push(e);return list;}
  function clearMounted(){
   for(const slot of defaultMounted.values())releaseSlot(slot);
   defaultMounted.clear();
  }
  function mountDefaultInto(win,doc,container,ownsNav,autos=autoEntries()){
   for(const [entry,slot]of defaultMounted){
    if(entries.get(entry.id)!==entry||entry.mode!=='auto'){defaultMounted.delete(entry);releaseSlot(slot);}
   }
   for(const entry of autos){
    const owns=ownsNav&&entry.visible&&!entry.defaultNavigation;
    const slot=defaultMounted.get(entry);
    if(slot){syncSlotNav(slot,owns);continue;}
    const section=doc.createElement('section');
    container.append(section);
    defaultMounted.set(entry,invokeMount(entry,win,doc,section,owns));
   }
  }
  return {entries,makeDefaultConfig,validateOpts,computeOverlayRect,surfaceSnapshot,register,list,
   autoEntries,defaultMounted,mountDefaultInto,clearMounted,releaseSlot,syncSlotNav,invokeMount,
   effectiveDefaultOverlay,resolvedModeOf,allowsNavigation,report,observeRange};
 }
// === END SECTION: control-surfaces ===

// === SECTION: program-runtime ===
function frameProgramKey(p){return p.owner+':'+p.id;}
function createSceneProgramRuntime(services) {
  'use strict';
  // Limit cached history by retained memory, never by accepted result size.
  const historyBytes = 8 * 1024 * 1024;
  let retainedBytes = 0;
  const instances = new Map(), workers = new Map(), jobs = new Map();
  let notifications;
  const runtimeId=globalThis.crypto?.randomUUID?.()||(Date.now().toString(36)+'-'+Math.random().toString(36).slice(2));
  let documentToken = services.getDocument().token, serial = 0, jobSerial = 0, disposed = false;
  const clock = () => performance.now();
  const error = (code, message) => Object.assign(new Error(message), {code});
  function problem(e){return {code:typeof e?.code==='string'?e.code:'PROGRAM_FAILED',message:String(e?.message??e)};}
  const clone = (value, transfer=[]) => structuredClone(value,{transfer});
  // Public observers receive every event. WebView2 only needs the final
  // panel state when a batch of main or Worker transitions has settled.
  function notify(detail){
    if(!services.onStatus&&!services.onStatusFlush)return;
    if(!notifications){
      notifications=[];
      setTimeout(()=>{
        const pending=notifications;
        notifications=null;
        for(const event of pending)try{services.onStatus(event);}catch{}
        services.onStatusFlush?.();
      },0);
    }
    if(services.onStatus)notifications.push(detail);
  }
  const available = plan => plan && (plan.availability === 'available' || plan.availability?.status === 'available');
  const invalidResult = message => { throw error('RESULT_NOT_JSON', message); };
  const json = (value, job) => frameCopyJson(value===undefined?null:value, invalidResult, {job});
  const statusOf = i => ({
      owner: i.owner,
      id: i.id,
      name: i.name,
      context: i.context,
      generation: i.generation,
      state: i.state,
      desired: i.desired,
      signature: i.signatureTag,
      startedAt: i.startedAt || null,
      updatedAt: i.updatedAt,
      error: i.error || null,
      reason: i.reason || null
    });
  function publish(i,state,reason=null,err=null){i.state=state;i.reason=reason;i.error=err?problem(err):null;i.updatedAt=clock();notify({type:'instance',...statusOf(i)});}
  function guard(i,requireReady=true){
    const document=services.getDocument();
    if(disposed||!i.live||instances.get(i.key)!==i||document.token!==i.documentToken)throw error('STALE_INSTANCE','Scene program belongs to an inactive document or activation');
    if(!document.ready){if(requireReady)throw error('NOT_READY','Native document is temporarily unavailable');return true;}
    const live=services.getPlan({owner:i.owner,id:i.id});
    if(!available(live)||live.signature!==i.signature)throw error('STALE_INSTANCE','Scene program descriptor or dependency changed');
    return true;
  }
  function guardedCall(i,name,args,gesture,defer){guard(i);return services.call(name,args,()=>guard(i),gesture,defer);}
  /* Shared implementation runs in main and in each named Worker. No source rewriting. */
  function createRealm(host){
    const modules=new Map(), active=new Map(), transfers=new WeakMap();let moduleBytes=0,pendingWork=0;
    const fail=(code,message)=>Object.assign(new Error(message),{code});
    function moduleFor(source){
      const key=source.signature;
      if(modules.has(key))return modules.get(key);
      const bytes=new TextEncoder().encode(source.text).length;

      moduleBytes+=bytes;
      let url;
      const promise=Promise.resolve().then(()=>{
        url=host.moduleURL?host.moduleURL(source.text):URL.createObjectURL(new Blob([source.text],{type:'text/javascript'}));
        return import(url);
      }).catch(e=>{if(modules.get(key)===promise){modules.delete(key);moduleBytes-=bytes;}throw e;}).finally(()=>{if(url&&!host.moduleURL)URL.revokeObjectURL(url);});
      modules.set(key,promise);return promise;
    }
    function assert(i){if(!i.live||active.get(i.key)!==i)throw fail('STALE_INSTANCE','Scene program activation has stopped');host.guard(i.key);}
    function cleanOne(i,fn){try{Promise.resolve(fn()).catch(e=>host.diagnostic(i.key,'cleanup',problem(e)));}catch(e){host.diagnostic(i.key,'cleanup',problem(e));}}
    function cleanup(i,fn){
      if(typeof fn!=='function')throw fail('INVALID_CLEANUP','cleanup expects a function');
      if(!i.live){cleanOne(i,fn);return ()=>{};}
      try{assert(i);}catch(e){cleanOne(i,fn);throw e;}

      i.cleanups.add(fn);return ()=>i.cleanups.delete(fn);
    }
    function contextFor(i,plan){
      const resources={
        listen(target,type,fn,options){assert(i);target.addEventListener(type,fn,options);cleanup(i,()=>target.removeEventListener(type,fn,options));return fn;},
        timeout(fn, ms, ...args) {
          assert(i);
          let forget = () => {};
          const id = setTimeout(() => {
              forget();
              try {
                assert(i);
                Promise.resolve(fn(...args)).catch(e => host.diagnostic(i.key, 'callback', problem(e)));
              } catch (e) {
                host.diagnostic(i.key, 'callback', problem(e));
              }
            }, ms);
          forget = cleanup(i, () => clearTimeout(id));
          return id;
        },
        interval(fn, ms, ...args) {
          assert(i);
          const id = setInterval(() => {
              try {
                assert(i);
                Promise.resolve(fn(...args)).catch(e => host.diagnostic(i.key, 'callback', problem(e)));
              } catch (e) {
                host.diagnostic(i.key, 'callback', problem(e));
              }
            }, ms);
          cleanup(i, () => clearInterval(id));
          return id;
        },
        animationFrame(fn) {
          assert(i);
          if (typeof requestAnimationFrame !== 'function')
            throw fail('UNAVAILABLE', 'requestAnimationFrame is unavailable in this realm');
          let forget = () => {};
          const id = requestAnimationFrame(time => {
              forget();
              try {
                assert(i);
                Promise.resolve(fn(time)).catch(e => host.diagnostic(i.key, 'callback', problem(e)));
              } catch (e) {
                host.diagnostic(i.key, 'callback', problem(e));
              }
            });
          forget = cleanup(i, () => cancelAnimationFrame(id));
          return id;
        },
        dom(node){assert(i);cleanup(i,()=>node.remove());return node;},
        objectURL(blob){assert(i);const url=URL.createObjectURL(blob);cleanup(i,()=>URL.revokeObjectURL(url));return url;}
      };
      const subscribeFn = (filterOrFn, maybeFn) => {
        assert(i);
        const fn = typeof filterOrFn === 'function' ? filterOrFn : maybeFn;
        const filter = typeof filterOrFn === 'function' ? {} : (filterOrFn && typeof filterOrFn === 'object' ? filterOrFn : {});
        if (typeof fn !== 'function') throw fail('INVALID_SUBSCRIPTION', 'subscribe expects a callback function');
        const entry = { filter, fn };
        i.subscriptions.add(entry);
        host.interests();
        const off = () => { if (i.subscriptions.delete(entry)) host.interests(); };
        cleanup(i, off);
        return off;
      };
      const addHook = (bucket, fn) => {
        assert(i);
        if (typeof fn !== 'function') throw fail('INVALID_HOOK', 'lifecycle hook expects a function');
        bucket.add(fn);
        host.interests();
        const off = () => { if (bucket.delete(fn)) host.interests(); };
        cleanup(i, off);
        return off;
      };
      const lifecycle = Object.freeze({
        onHistory: fn => addHook(i.lifecycle.onHistory, fn),
        onBeforeSave: fn => addHook(i.lifecycle.onBeforeSave, fn),
        onFrame: fn => addHook(i.lifecycle.onFrame, fn)
      });
      const input={};
      const send=fn=>{assert(i);return input.issue?input.issue(fn):fn();};
      const ctx={owner:plan.owner,id:plan.id,name:plan.name,context:plan.context,params:structuredClone(plan.params||{}),bindings:structuredClone(plan.bindings||{}),signal:i.controller.signal,
        cleanup:fn=>cleanup(i,fn),resources,subscribe:subscribeFn,lifecycle,
        import:alias=>{assert(i);if(!Object.hasOwn(plan.imports||{},alias))throw fail('UNKNOWN_IMPORT','Unknown internal source alias: '+alias);return moduleFor(plan.imports[alias]);},
        call:(name,args={})=>send((gesture,defer)=>host.call(i.key,name,args,gesture,defer)),
        listTools:()=>{assert(i);return host.listTools(i.key);},
        transfer:(value,transfer=[])=>{assert(i);const envelope={};transfers.set(envelope,{value,transfer});return envelope;}
      };
      ctx.frame=Object.freeze({call:ctx.call,listTools:ctx.listTools,
        ...(host.batch?{batch:(calls,opts)=>send((gesture,defer)=>host.batch(calls,opts,gesture,defer))}:{})});
      ctx.api=ctx.frame;
      if(host.getControl)ctx.control=Object.freeze({
        register:(mount,options)=>{assert(i);const unregister=host.getControl().register(mount,options,input);cleanup(i,unregister);return unregister;},
        open:id=>{assert(i);return host.getControl().open(id);},
        close:id=>{assert(i);return host.getControl().close(id);},
        focus:id=>{assert(i);return host.getControl().focus(id);},
        update:(id,patch)=>{assert(i);return host.getControl().update(id,patch);},
        remove:id=>{assert(i);return host.getControl().remove(id);},
        list:()=>{assert(i);return host.getControl().list();},
        inspect:id=>{assert(i);return host.getControl().inspect(id);},
        fullscreen:enabled=>{assert(i);return host.getControl().fullscreen(enabled);}
      });
      if(host.getCore)Object.defineProperty(ctx,'core',{enumerable:true,get(){assert(i);return host.getCore(i.key);}});
      return Object.freeze(ctx);
    }
    async function start(key,plan){
      pendingWork++;
      const i={key,live:true,cleanups:new Set(),subscriptions:new Set(),lifecycle:{onHistory:new Set(),onBeforeSave:new Set(),onFrame:new Set()},controller:new AbortController(),namespace:null,hooks:null};active.set(key,i);
      try{
        const namespace=await moduleFor(plan.source);assert(i);i.namespace=namespace;
        const hooks=typeof namespace.activate==='function'?await namespace.activate(contextFor(i,plan)):null;
        if(hooks!==null&&hooks!==undefined&&(typeof hooks!=='object'||Array.isArray(hooks)))throw fail('INVALID_ACTIVATION','activate(ctx) must return an object or nothing');
        i.hooks=hooks||{};
        if(typeof i.hooks.dispose==='function')cleanup(i,()=>i.hooks.dispose());
        if(typeof i.hooks.onHistory==='function')i.lifecycle.onHistory.add(i.hooks.onHistory);
        if(typeof i.hooks.onBeforeSave==='function')i.lifecycle.onBeforeSave.add(i.hooks.onBeforeSave);
        if(typeof i.hooks.onFrame==='function')i.lifecycle.onFrame.add(i.hooks.onFrame);
        host.interests();
        assert(i);
        return {
          exports: [
            ...new Set([
                ...Object.keys(namespace).filter(k => k !== 'activate' && typeof namespace[k] === 'function'),
                ...Object.keys(i.hooks.exports || {}).filter(k => typeof i.hooks.exports[k] === 'function')
              ])
          ]
        };
      }catch(e){stop(key);throw e;}finally{pendingWork--;}
    }
    function stop(key){const i=active.get(key);if(!i)return;i.live=false;active.delete(key);host.interests();i.subscriptions.clear();i.lifecycle.onHistory.clear();i.lifecycle.onBeforeSave.clear();i.lifecycle.onFrame.clear();i.controller.abort();for(const fn of i.cleanups){i.cleanups.delete(fn);cleanOne(i,fn);}i.hooks=null;i.namespace=null;}
    // A subscription can change its filter in place. Only lifecycle-only programs
    // can skip entire classes of events before the host takes a pose snapshot.
    function eventMask(){
      let mask=0;
      for(const i of active.values()){
        if(i.subscriptions.size)return 7;
        if(i.lifecycle.onHistory.size)mask|=1;
        if(i.lifecycle.onFrame.size)mask|=2;
      }
      return mask;
    }
    function matchesSubscription(filter, ev){
      if(!filter||typeof filter!=='object')return true;
      if(Array.isArray(filter.events)&&filter.events.length&&!filter.events.includes(ev.type))return false;
      if(filter.objects&&filter.objects!=='all'){
        const wanted=Array.isArray(filter.objects)?filter.objects:[filter.objects];
        const ids=Array.isArray(ev.objects)?ev.objects:[];
        if(!ids.some(id=>wanted.includes(id)))return false;
      }
      if(filter.fields&&filter.fields!=='all'){
        const wanted=Array.isArray(filter.fields)?filter.fields:[filter.fields];
        const fs=Array.isArray(ev.fields)?ev.fields:[];
        if(!fs.some(f=>wanted.includes(f?.name)||wanted.includes(f?.owner+':'+f?.name)))return false;
      }
      return true;
    }
    async function dispatchEvent(key, payload){
      const targets=key?[active.get(key)].filter(Boolean):[...active.values()];
      for(const i of targets){
        if(!i.live)continue;
        const ev=structuredClone(payload);
        for(const sub of [...i.subscriptions]){
          if(!i.live)break;
          if(!matchesSubscription(sub.filter,ev))continue;
          try{await Promise.resolve(sub.fn(ev));}catch(e){host.diagnostic(i.key,'subscription',problem(e));}
        }
        if(ev.type==='history'&&i.lifecycle.onHistory.size){
          for(const fn of [...i.lifecycle.onHistory]){
            if(!i.live)break;
            try{await Promise.resolve(fn({action:ev.history||ev.reason||'undo',objects:ev.objects,poses:ev.poses,frame:ev.frame,playing:ev.playing,revision:ev.revision}));}
            catch(e){host.diagnostic(i.key,'onHistory',problem(e));}
          }
        }
        if(ev.type==='frame'&&i.lifecycle.onFrame.size){
          for(const fn of [...i.lifecycle.onFrame]){
            if(!i.live)break;
            try{await Promise.resolve(fn({frame:ev.frame,playing:ev.playing,objects:ev.objects,poses:ev.poses,revision:ev.revision}));}
            catch(e){host.diagnostic(i.key,'onFrame',problem(e));}
          }
        }
      }
      return {delivered:targets.length};
    }
    async function runBeforeSave(key, detail){
      const targets=key?[active.get(key)].filter(Boolean):[...active.values()];
      let ran=0;
      for(const i of targets){
        if(!i.live||!i.lifecycle.onBeforeSave.size)continue;
        for(const fn of [...i.lifecycle.onBeforeSave]){
          if(!i.live)break;
          ran++;
          try{
            await Promise.race([
              Promise.resolve(fn(structuredClone(detail||{}))),
              new Promise((_,rej)=>setTimeout(()=>rej(fail('BEFORE_SAVE_TIMEOUT','onBeforeSave hook exceeded 5000ms budget')),5000))
            ]);
          }catch(e){host.diagnostic(i.key,'onBeforeSave',problem(e));}
        }
      }
      return {ran};
    }
    async function invoke(key,method,args,message=false){

      const i=active.get(key);if(!i)throw fail('NOT_RUNNING','Scene program is not active');assert(i);
      const fn=message?i.hooks?.onMessage:(Object.hasOwn(i.hooks?.exports||{},method)?i.hooks.exports[method]:(method!=='activate'&&Object.hasOwn(i.namespace||{},method)?i.namespace[method]:null));
      if(typeof fn!=='function')throw fail('UNKNOWN_EXPORT',message?'Scene program has no onMessage handler':'Unknown callable export: '+method);
      pendingWork++;try{const result=await fn.apply(i.hooks,message?[args]:args);assert(i);
      return transfers.get(result)||{value:result,transfer:[]};}finally{pendingWork--;}
    }
    function clearModules(){modules.clear();moduleBytes=0;}
    return {start,stop,invoke,dispatchEvent,runBeforeSave,clearModules,eventMask,stats:()=>({modules:modules.size,moduleBytes,pendingWork,activations:active.size,resources:[...active.values()].reduce((n,i)=>n+i.cleanups.size,0)})};
  }
  let eventMask=0;
  function interests(){
    let next=main.eventMask();
    for(const w of workers.values())next|=w.eventMask;
    if(next!==eventMask){eventMask=next;services.onEventMask?.(next);}
  }
  const main=createRealm({
    interests, batch:services.batch,
    guard:key=>{const i=[...instances.values()].find(value=>value.realmKey===key);if(!i)throw error('STALE_INSTANCE','Activation no longer exists');guard(i,false);},
    call:(key,name,args,gesture,defer)=>{const i=[...instances.values()].find(value=>value.realmKey===key);if(!i)throw error('STALE_INSTANCE','Activation no longer exists');return guardedCall(i,name,args,gesture,defer);},
    listTools: () => services.listTools(),
    getControl: services.getControl ? () => services.getControl() : undefined,
    getCore: key => {
      const i = [...instances.values()].find(value => value.realmKey === key);
      if (!i) throw error('STALE_INSTANCE', 'Activation no longer exists');
      guard(i, false);
      return services.getCore();
    }, moduleURL: services.moduleURL,
    diagnostic:(key,phase,detail)=>notify({type:'diagnostic',context:'main',activation:key,phase,error:detail})
  });
  function workerBootstrap(realmFactory){
    const requests=new Map(), alive=new Set();let serial=0;
    function rpc(key,type,payload){
      if(!alive.has(key))return Promise.reject(Object.assign(new Error('Activation stopped'),{code:'STALE_INSTANCE'}));

      const id=++serial;return new Promise((resolve,reject)=>{requests.set(id,{resolve,reject});try{postMessage({type,id,key,...payload});}catch(e){requests.delete(id);reject(e);}});
    }
    const realm=realmFactory({
      interests:()=>postMessage({type:'interests',mask:realm.eventMask()}),
      guard:key=>{if(!alive.has(key))throw Object.assign(new Error('Activation stopped'),{code:'STALE_INSTANCE'});},
      call:(key,name,args)=>rpc(key,'api',{name,args}),listTools:key=>rpc(key,'tools',{}),
      diagnostic:(key,phase,error)=>postMessage({type:'diagnostic',key,phase,error})
    });
    onmessage=event=>{
      const m=event.data;
      if(m.type==='response'){const r=requests.get(m.id);if(!r)return;requests.delete(m.id);m.error?r.reject(Object.assign(new Error(m.error.message),{code:m.error.code})):r.resolve(m.value);return;}
      if(m.type!=='request')return;
      (async()=>{
        try{
          let output;
          if(m.operation==='start'){alive.add(m.key);try{output={value:await realm.start(m.key,m.plan),transfer:[]};}catch(e){alive.delete(m.key);throw e;}}
          else if(m.operation==='stop'){alive.delete(m.key);realm.stop(m.key);output={value:{stopped:true},transfer:[]};}
          else if(m.operation==='invoke')output=await realm.invoke(m.key,m.method,m.args,false);
          else if(m.operation==='message')output=await realm.invoke(m.key,null,m.data,true);
          else if(m.operation==='event')output={value:await realm.dispatchEvent(m.key||null,m.payload),transfer:[]};
          else if(m.operation==='beforeSave')output={value:await realm.runBeforeSave(m.key||null,m.detail),transfer:[]};
          else throw Object.assign(new Error('Unknown Worker operation'),{code:'INVALID_OPERATION'});
          postMessage({type:'result',id:m.id,value:output.value},output.transfer);
        }catch(e){try{postMessage({type:'result',id:m.id,error:problem(e)});}catch(_) {}}
      })();
    };
  }
  function createWorker(context){

    const source=problem.toString()+';('+workerBootstrap.toString()+')('+createRealm.toString()+');';
    let url=null,worker;
    if(services.createWorker)worker=services.createWorker(source,context);
    else{url=URL.createObjectURL(new Blob([source],{type:'text/javascript'}));try{worker=new Worker(url,{type:'module',name:context});}catch(e){URL.revokeObjectURL(url);throw e;}}
    const w={context,worker,url,requests:new Map(),serial:0,live:true,eventMask:0};workers.set(context,w);
    worker.onmessage=event=>{
      if(!w.live)return;const m=event.data;
      if(m.type==='interests'){w.eventMask=m.mask;interests();return;}
      if (m.type === 'result') {
        const request = w.requests.get(m.id);
        if (!request) return;
        w.requests.delete(m.id);
        m.error ? request.reject(Object.assign(new Error(m.error.message), { code: m.error.code })) :
          request.resolve(m.value);
        return;
      }
      if(m.type==='diagnostic'){notify({type:'diagnostic',context,activation:m.key,phase:m.phase,error:m.error});return;}
      if(m.type==='api'||m.type==='tools'){
        const i=[...instances.values()].find(value=>value.realmKey===m.key&&value.context===context);
        Promise.resolve().then(()=>{if(!i)throw error('STALE_INSTANCE','Activation no longer exists');guard(i);return m.type==='api'?guardedCall(i,m.name,m.args):services.listTools();}).then(value=>{
          if(w.live)try{worker.postMessage({type:'response',id:m.id,value});}catch(e){worker.postMessage({type:'response',id:m.id,error:problem(e)});}
        },e=>{if(w.live)worker.postMessage({type:'response',id:m.id,error:problem(e)});});
      }
    };
    worker.onerror=event=>{event.preventDefault?.();terminate(context,'worker-error',error('WORKER_FAILED',event.message||'Worker failed'));};
    worker.onmessageerror=()=>terminate(context,'worker-message-error',error('CLONE_FAILED','Worker message could not be deserialized'));
    return w;
  }
  function request(w,payload,transfer=[]){
    if(!w.live)return Promise.reject(error('CONTEXT_TERMINATED','Worker context is terminated'));

    const id=++w.serial;return new Promise((resolve,reject)=>{w.requests.set(id,{resolve,reject});try{w.worker.postMessage({type:'request',id,...payload},transfer);}catch(e){w.requests.delete(id);reject(e);}});
  }
  function cancelJobs(i, reason, err = null) {
    for (const job of jobs.values())
      if (job.instance === i && ['queued', 'running'].includes(job.state)) {
      job.state = err ? 'error' : 'cancelled';
      job.error = err ? problem(err) : { code: 'STALE_INSTANCE', message: reason };
      retainJob(job);
    }
  }
  function invalidate(i,reason,err=null){if(!i.live)return;i.live=false;cancelJobs(i,reason,err);publish(i,err?'error':'stopped',reason,err);}
  function terminate(context,reason,err=null){
    const w=workers.get(context);
    const affected=[];
    for (const i of instances.values())
      if (i.context === context && (i.live || i.state === 'stopping' && reason !== 'last-instance-stopped')) {
      if (i.live) invalidate(i, reason, err);
      else publish(i, err ? 'error' : 'stopped', reason, err);
      if (reason !== 'last-instance-stopped') i.desired = false;
      affected.push({ owner: i.owner, id: i.id });
    }
    if (w) {
      w.live = false;
      workers.delete(context);interests();
      w.worker.terminate();
      if (w.url) URL.revokeObjectURL(w.url);
      for (const r of w.requests.values())
        r.reject(err || error('CONTEXT_TERMINATED', 'Named Worker context stopped'));
      w.requests.clear();
    }
    if(affected.length)notify({type:'context-terminated',context,reason,affected});return affected;
  }
  function retire(i,reason){
    if(!i.live)return i.stopPromise||Promise.resolve({affected:[]});
    invalidate(i,reason);publish(i,'stopping',reason);
    i.stopPromise=new Promise((resolve,reject)=>setTimeout(()=>{
      const finish=()=>{if(i.state==='stopping')publish(i,'stopped',reason);resolve({affected:[{owner:i.owner,id:i.id}]});};
      if(i.context==='main'){try{main.stop(i.realmKey);finish();}catch(e){reject(e);}return;}
      const w=workers.get(i.context);if(!w){finish();return;}
      request(w,{operation:'stop',key:i.realmKey}).then(()=>{
        if(workers.get(i.context)===w&&![...instances.values()].some(peer=>peer.live&&peer.context===i.context))terminate(i.context,'last-instance-stopped');
        finish();
      },e=>{if(e.code==='CONTEXT_TERMINATED')finish();else reject(e);});
    },0));i.stopPromise.catch(()=>{});return i.stopPromise;
  }
  function retainJob(j) {
    if (j.finishedAt!==null) return;
    j.finishedAt=clock();
    j.instance=null;
    if(j.error)j.bytes+=2*(j.error.message.length+j.error.code.length);
    retainedBytes+=j.bytes;
    if (retainedBytes<=historyBytes) return;
    for (const [id,old] of jobs) {
      if (old===j||old.finishedAt===null) continue;
      jobs.delete(id);
      retainedBytes-=old.bytes;
      if (retainedBytes<=historyBytes) break;
    }
  }
  function admit(){
    if(disposed)throw error('RUNTIME_DISPOSED','Scene program runtime is disposed');
  }
  function job(operation,i,run){
    admit();
    const id='scene-job-'+runtimeId+'-'+(++jobSerial),j={jobId:id,bytes:384,operation,state:'queued',createdAt:clock(),startedAt:null,finishedAt:null,instance:i};jobs.set(id,j);
    setTimeout(()=>{
      if(j.state!=='queued')return;j.state='running';j.startedAt=clock();
      Promise.resolve().then(run).then(value => {
          if (j.state !== 'running') return;
          try {
            j.result = json(value,j);
            j.state = 'completed';
          } catch (e) {
            j.error = problem(e);
            j.state = 'error';
          }
        }, e => {
          if (j.state === 'running') {
            j.state = 'error';
            j.error = problem(e);
          }
        }).finally(() => {
          if (j.state === 'running') return;
          retainJob(j);
          notify({ type: 'job', jobId: id, operation, state: j.state, error: j.error || null });
        });
    },0);
    return {jobId:id,operation,state:'queued',owner:i?.owner||null,id:i?.id||null};
  }
  function requirePlan(target){
    if(disposed)throw error('RUNTIME_DISPOSED','Scene program runtime is disposed');
    const document=services.getDocument();if(document.token!==documentToken)reconcile({reason:'document-changed'});
    if(!document.ready)throw error('NOT_READY','Native document is not ready');
    const p=services.getPlan(target);if(!p)throw error('MISSING_PROGRAM','Scene program descriptor does not exist');
    if(!available(p))throw error('UNAVAILABLE_PROGRAM','Scene program dependencies are unavailable: '+JSON.stringify(p.availability));return p;
  }
  function prepare(plan){
    const key=frameProgramKey(plan);
    const i = {
      key,
      owner: plan.owner,
      id: plan.id,
      name: plan.name || '',
      context: plan.context,
      signature: plan.signature,
      generation: ++serial,
      documentToken: services.getDocument().token,
      desired: true,
      live: true,
      state: 'queued',
      updatedAt: clock()
    };
    let hash=2166136261;for(let at=0;at<plan.signature.length;at++)hash=Math.imul(hash^plan.signature.charCodeAt(at),16777619);i.signatureTag=(hash>>>0).toString(16)+':'+plan.signature.length;
    i.realmKey=key+':'+i.generation;instances.set(key,i);return i;
  }
  async function launch(i,plan){
    try{
      guard(i);publish(i,'starting');
      const result=i.context==='main'?await main.start(i.realmKey,plan):await request(workers.get(i.context)||createWorker(i.context),{operation:'start',key:i.realmKey,plan});
      guard(i,false);i.startedAt=clock();publish(i,'running');return {...statusOf(i),exports:result.exports};
  } catch (e) {
    if (i.live) {
      invalidate(i,
        e.code === 'NOT_READY' && !services.getDocument().ready ? 'native-not-ready' : 'activation-failed',
        e
      );
      if (i.context === 'main') main.stop(i.realmKey);
      else if (![...instances.values()].some(peer => peer.live && peer.context === i.context))
        terminate(i.context, 'activation-failed');
    }
    throw e;
  }
  }
  function start(target){
    admit();
    const plan=requirePlan(target),old=instances.get(frameProgramKey(plan));
    if(old?.live&&old.signature===plan.signature)return job('start',old,()=>statusOf(old));
    if(old?.live)retire(old,'restart').catch(e=>notify({type:'diagnostic',phase:'cleanup',error:problem(e)}));const i=prepare(plan);return job('start',i,()=>launch(i,plan));
  }
  function stop(target){
    admit(true);
    const i = instances.get(frameProgramKey(target));
    if (!i) {
      const plan = services.getPlan(target);
      if (!plan)
        throw error('MISSING_PROGRAM', 'Scene program descriptor does not exist');
      const stopped = prepare(plan);
      stopped.desired = false;
      stopped.live = false;
      publish(stopped, 'stopped', 'explicit-stop');
      return job('stop', null, () => ({ affected: [statusOf(stopped)] }));
    }
    i.desired=false;const completion=retire(i,'explicit-stop');return job('stop',null,async()=>({context:i.context,...await completion}));
  }
  function restart(target) {
    admit();
    const plan = requirePlan(target), old = instances.get(frameProgramKey(plan));
    if (old?.live)
      retire(old, 'explicit-restart').catch(e => notify({ type: 'diagnostic', phase: 'cleanup',
          error: problem(e)
        }));
    const i = prepare(plan);
    return job('restart', i, () => launch(i, plan));
  }
  function terminateContext({ context }) {
    admit(true);
    if (typeof context !== 'string' || !/^worker:[A-Za-z0-9_.-]+$/.test(context))
      throw error('INVALID_CONTEXT', 'Only a named Worker context can be terminated');
    const affected = terminate(context, 'explicit-termination');
    return job('terminateContext', null, () => ({ context, affected }));
  }
  function running(target){const i=instances.get(frameProgramKey(target));if(!i||i.state!=='running')throw error('NOT_RUNNING','Scene program is not running');guard(i);return i;}
  async function direct(target,message=false){
    const i=running(target),payload=message?target.data:(target.args||[]),transfer=target.transfer||[];
    if(!message&&!Array.isArray(payload))throw error('INVALID_ARGS','Native export args must be an array');
    if (i.context !== 'main')
      return request(workers.get(i.context),
      {
        operation: message ? 'message' : 'invoke', key: i.realmKey, method: target.method,
        ...(message ? { data: payload }: { args: payload })
      },
      transfer
    ).then(value => {
        guard(i, false);
        return value;
      });
    const copy=clone(payload,transfer);const result=await main.invoke(i.realmKey,target.method,copy,message);guard(i,false);return clone(result.value,result.transfer);
  }
  function invoke(target) {
    admit();
    const i = running(target), args = json(target.args || []);
    if (!Array.isArray(args))
      throw error('INVALID_ARGS', 'Export args must be an array');
    return job('invoke', i, () => direct({ ...target, args, transfer: [] }));
  }
  function reconcile({reason='metadata'}={}){
    if(disposed)return {disposed:true};
    const document=services.getDocument(),newDocument=document.token!==documentToken;
    if (newDocument) {
      for (const context of [...workers.keys()])
        terminate(context, 'document-changed');
      for (const i of instances.values())
        if (i.context === 'main')
        retire(i, 'document-changed').catch(e => notify({ type: 'diagnostic', phase: 'cleanup',
            error: problem(e)
          }));
      main.clearModules();
      instances.clear();
      documentToken = document.token;
    }
    if(!document.ready)return {ready:false,instances:instances.size};
    const plans=services.readPlans(),byKey=new Map(plans.map(p=>[frameProgramKey(p),p])),restartPlans=[];
    for(const [key,i] of instances){
      const plan=byKey.get(key);
      if(!plan){retire(i,'descriptor-removed').catch(e=>notify({type:'diagnostic',phase:'cleanup',error:problem(e)}));instances.delete(key);continue;}
      if(i.live&&(!available(plan)||plan.signature!==i.signature)){
        retire(i,available(plan)?'descriptor-changed':'dependency-unavailable').catch(e=>notify({type:'diagnostic',phase:'cleanup',error:problem(e)}));
        if(available(plan))restartPlans.push(plan);
      }
      else if(!i.live&&i.desired&&['dependency-unavailable','descriptor-changed','native-not-ready'].includes(i.reason)&&available(plan))restartPlans.push(plan);
    }
    const receipts=[];
    for(const p of restartPlans){try{receipts.push(start(p));}catch(e){notify({type:'diagnostic',phase:'reconcile',error:problem(e)});}}
    for (const p of plans) {
      if (p.ready && available(p) && !instances.has(frameProgramKey(p))) {
        try {
          receipts.push(start(p)); } catch (e) {
          notify({
              type: 'diagnostic', phase: 'autostart', owner: p.owner, id: p.id, error: problem(e)
            });
        }
      }
    }
    return {ready:true,reason,instances:instances.size,jobs:receipts};
  }
  function status(target){
    if (target?.owner !== undefined) {
      const i = instances.get(frameProgramKey(target)), plan = services.getPlan(target);
      return i ? statusOf(i) : plan ? {
        owner: plan.owner, id: plan.id, name: plan.name, context: plan.context, state: 'idle',
        availability: plan.availability, error: plan.error || null
      }: null;
    }
    return {
      ready: !!services.getDocument().ready,
      disposed,
      instances: [...instances.values()].map(statusOf),
      contexts: [...workers.values()].map(w => ({
            context: w.context, pendingRequests: w.requests.size,
            instances: [...instances.values()].filter(i => i.live && i.context === w.context).length
          })),
      main: main.stats(),
      jobs: {
        retained: jobs.size,
        pending: [...jobs.values()].filter(j => ['queued', 'running'].includes(j.state)).length
      },
      limits: {jobs:null, resultBytes:null, historyBytes}
    };
  }
  function poll({jobId}){const j=jobs.get(jobId);if(!j)throw error('MISSING_JOB','Scene program job expired or does not exist');const {instance,bytes,...value}=j;return clone(value);}
  function dispose() {
    if (disposed) return;
    for (const context of [...workers.keys()])
      terminate(context, 'runtime-disposed');
    for (const i of instances.values())
      if (i.context === 'main')
      retire(i, 'runtime-disposed').catch(e => notify({ type: 'diagnostic', phase: 'cleanup',
          error: problem(e)
        }));
    disposed = true;
    main.clearModules();
    instances.clear();
    for (const j of jobs.values())
      if (['queued', 'running'].includes(j.state)) {
      j.state = 'cancelled';
      j.error = { code: 'RUNTIME_DISPOSED', message: 'Runtime disposed' };
      retainJob(j);
    }
    notify({ type: 'disposed' });
  }
  async function dispatchEvent(payload,type=payload.type){
    const bit=type==='history'?1:type==='frame'?2:type?4:7;
    if(disposed||!(eventMask&bit))return {delivered:0};
    const runningList=[...instances.values()].filter(i=>i.live&&i.state==='running');
    if(!runningList.length)return {delivered:0};
    // Defer pose snapshots until an editor or worker is actually listening.
    if(typeof payload==='function')payload=payload();
    const tasks=[];
    const mainActive=runningList.some(i=>i.context==='main');
    if(mainActive&&(main.eventMask()&bit))tasks.push(main.dispatchEvent(null,payload).catch(e=>notify({type:'diagnostic',phase:'event',error:problem(e)})));
    const workerContexts=new Set(runningList.filter(i=>i.context!=='main').map(i=>i.context));
    for(const ctx of workerContexts){
      const w=workers.get(ctx);
      if(w?.live&&(w.eventMask&bit))tasks.push(request(w,{operation:'event',payload}).catch(e=>notify({type:'diagnostic',phase:'event',context:ctx,error:problem(e)})));
    }
    await Promise.allSettled(tasks);
    return {delivered:runningList.length};
  }
  async function runBeforeSave(detail){
    if(disposed)return {ran:0};
    const runningList=[...instances.values()].filter(i=>i.live&&i.state==='running');
    if(!runningList.length)return {ran:0};
    let ran=0;
    if(runningList.some(i=>i.context==='main')){
      const r=await main.runBeforeSave(null,detail).catch(e=>{notify({type:'diagnostic',phase:'onBeforeSave',error:problem(e)});return {ran:0};});
      ran+=r?.ran||0;
    }
    const workerContexts=new Set(runningList.filter(i=>i.context!=='main').map(i=>i.context));
    for(const ctx of workerContexts){
      const w=workers.get(ctx);
      if(w?.live){
        const r=await request(w,{operation:'beforeSave',detail}).catch(e=>{notify({type:'diagnostic',phase:'onBeforeSave',context:ctx,error:problem(e)});return {ran:0};});
        ran+=r?.ran||0;
      }
    }
    return {ran};
  }
  return Object.freeze({start,stop,restart,invoke,status,poll,reconcile,dispose,terminateContext,dispatchEvent,runBeforeSave,invokeDirect:target=>direct(target,false),postMessage:target=>direct(target,true)});
}

// The VM owns Blob URLs and ESM lifetimes. Core output refers to each
// module once, even if many owners import the same source under many names.
function createSceneProgramPlans({getDocument,collect}){
 let cache,byId,versions=new Map();
 function read(){
   if(cache)return cache;
   if(!getDocument().ready)return [];
   const {plans,sources}=collect(),next=new Map();
   for(const source of sources){
     const key=frameProgramKey(source),old=versions.get(key);
     source.signature=old&&old.revision===source.revision&&old.text===source.text?
       old.signature:crypto.randomUUID();
     next.set(key,source);
   }
   byId=new Map();
   for(const p of plans){
     if(p.source!==null){
       p.source=sources[p.source];
       p.signature+=p.source.signature;
     }
     for(const name of Object.keys(p.imports)){
       const slot=p.imports[name];
       if(slot===null)continue;
       const src=p.imports[name]=sources[slot];
       p.signature+=src.signature;
     }
     byId.set(frameProgramKey(p),p);
   }
   versions=next;
   return cache=plans;
 }
 return Object.freeze({
   read,get(target){read();return byId?.get(frameProgramKey(target))??null;},
   invalidate({document=false}={}){cache=byId=null;if(document)versions.clear();}
 });
}
// === END SECTION: program-runtime ===

// F27 C2. Only synthetic scenes in isolated hardware hosts. Run with --headless.
import assert from 'node:assert/strict';
import {mkdir,mkdtemp,rm,writeFile} from 'node:fs/promises';
import {join,relative,sep} from 'node:path';
import {webHost,desktopHost,output} from './ungroup-baseline-hosts.mjs';
import {repoRoot} from './native-test-harness.mjs';
import {H} from './hash-codec-fixture.mjs';

assert.ok(process.argv.includes('--headless'),'Run with --headless');
const limit=1048576, divider='\n\n--- Imported scene documentation ---\n';
const note=(id,prose=id)=>'  α 😀\n\tObject: '+id+'\t\r\nObject: '+prose+' is a sample, not a link.\n  ';
const save=async call=>{
  const file=await call('scene.saveAs',{name:'documentation.hash',includeData:true,download:false});
  try { assert.ok(file.base64); return Buffer.from(file.base64,'base64'); }
  finally { if(file.transfer)await call('scene.export.release',{id:file.transfer.id}); }
};
const open=(call,bytes)=>call('scene.open',{name:'documentation.hash',base64:bytes.toString('base64')});
const textOf=async bytes=>{
  const file=new Blob([bytes]), row=(await H.index(file)).get(H.K.parameters);
  return row?(await H.read(file,row)).documentation||'':'';
};
async function rewrite(bytes,documentation){
  const file=new Blob([bytes]), row=(await H.index(file)).get(H.K.parameters);
  const value={...await H.read(file,row),documentation};
  const {blob}=await H.pack({id:H.K.parameters,type:H.T.value,value});
  return Buffer.concat([bytes.subarray(0,row.offset-26),Buffer.from(await blob.arrayBuffer()),bytes.subarray(row.offset+row.length)]);
}
// Run with --cost against a packaged pair. Times include the automation transport.
async function cost(call) {
  const {authorFile}=await import('./document-author-fixtures.mjs');
  const groups=Array.from({length:1024},(_,i)=>({hash:(i+1).toString(16).padStart(32,'0'),name:'Row '+i}));
  const source=groups.map(o=>'Object: '+o.hash+'\n').join('')+'a'.repeat(262144)+'😀';
  await call('scene.new');
  await call('scene.open',await authorFile({groups,documentation:source}));
  const read=()=>call('docs.inspect'), search=()=>call('docs.search',{query:'a'.repeat(1023)+'b'});
  const rows={inspect:[],search:[]};
  for (let i=-3;i<12;i++) {
    const t=performance.now(), r=await read(), u=performance.now(), s=await search(), v=performance.now();
    assert.equal(r.references.length,groups.length);
    assert.ok(r.references.every(ref=>ref.status==='present'));
    assert.equal(s.matches.length,0);
    if (i>=0) { rows.inspect.push(u-t); rows.search.push(v-u); }
  }
  return rows;
}
const measuring=process.argv.includes('--cost');
const hosts={}, fixtures={};
const failures=[];
async function check(label,run){
  try { await run(); console.log('PASS',label); }
  catch(error){
    const message=error.message.slice(0,360);
    failures.push({label,message});
    console.error('FAIL',label,message,error.stack?.split('\n').find(s=>s.includes('documentation-interchange.mjs')));
  }
}
async function replay(host,call,dir){
  const get=()=>call('docs.get');
  const set=async text=>call('docs.update',{version:(await get()).version,text});
  const reset=()=>call('scene.new');
  const group=async name=>(await call('scene.create',{type:'group',name})).hash;
  const ids=async()=>(await call('scene.inspect')).objects.map(o=>o.hash);
  const history=action=>call('edit.history',{action});
  const merge=path=>call('scene.merge',{url:host==='web'?'/'+relative(repoRoot,path).split(sep).join('/'):path});
  const equalText=async expected=>{
    const {text}=await get();
    assert.ok(text===expected,'Text differs, expected '+expected.length+' UTF-16 units, received '+text.length);
  };
  const test=(label,run)=>check(host+' '+label,async()=>{await reset(); await run();});
  await test('G12-02 fresh empty epoch',async()=>{
    const before=await get();
    await reset();
    const now=await get();
    assert.equal(now.text,'');
    assert.notEqual(now.version,before.version);
    await assert.rejects(()=>call('docs.create',{version:before.version,text:'late'}));
    assert.deepEqual(await get(),now);
    await call('docs.create',{version:now.version,text:'current'});
    await equalText('current');
  });
  await test('G12-02 structured stale writes',async()=>{
    const {version}=await get();
    const current=await set('  😀 alpha\n  ');
    const stale={text:'late',version};
    const replace={start:2,end:4,expected:'x',text:'!',version:current.version};
    const commands=['create','update','delete','replace'].map(name=>({
      name:'docs.'+name,args:name==='delete'?{version}:name==='replace'?replace:stale
    }));
    const receipt=await call('api.batch',{commands,continueOnError:true});
    assert.deepEqual(receipt.results.map(row=>row.error?.code),commands.map(()=>'CONFLICT'));
    assert.equal(receipt.completed,0);
    assert.equal((await get()).version,current.version);
    await equalText(current.text);
    await call('docs.replace',{...replace,expected:'😀'});
    await equalText('  ! alpha\n  ');
  });
  await test('G19-01 literal search',async()=>{
    const {version}=await set('😀x\nα😀x x');
    const result=await call('docs.search',{query:'😀x'});
    assert.deepEqual(result,{version,matches:[{start:0,end:3},{start:5,end:8}],truncated:false});
    for(const n of [1000,1001]){
      const updated=await set('α'.repeat(2*n));
      const r=await call('docs.search',{query:'αα'});
      assert.equal(r.version,updated.version);
      assert.equal(r.matches.length,1000);
      assert.equal(r.truncated,n>1000);
      assert.deepEqual(r.matches.at(-1),{start:1998,end:2000});
    }
  });
  await test('G19-01 blank normalization and no-op',async()=>{
    const before=await get();
    await set(' \t\n\u00a0');
    assert.deepEqual(await get(),before);
  });
  await test('G19-02 save and decode',async()=>{
    const id=await group('Source'), text=note(id);
    await set(text);
    const bytes=await save(call);
    assert.equal(await textOf(bytes),text);
    fixtures[host]={id,text,bytes};
  });
  await test('G19-02 keep literal tag 12 text through open and save',async()=>{
    const id=fixtures[host].id;
    const text='\ud803\nObject: '+id+'\r\nObject: bad\udc00\n\ud804A\udfff 😀 Ω';
    await open(call,await rewrite(fixtures[host].bytes,text));
    assert.equal(await textOf(await save(call)),text);
    const original=await get();
    assert.equal(original.text,text);
    const inspected=await call('docs.inspect');
    assert.equal(inspected.length,text.length);
    assert.deepEqual(inspected.references,[
      {line:2,hash:id,status:'present'},{line:3,hash:'bad\udc00',status:'invalid'}
    ]);
    inspected.references[0].hash='detached';
    assert.equal((await call('docs.inspect')).references[0].hash,id);
    const low=text.indexOf('\udc00'), matches=()=>call('docs.search',{query:'\udc00'});
    const first=await matches();
    assert.deepEqual(first.matches,[{start:low,end:low+1}]);
    first.matches[0].start=-1;
    assert.equal((await matches()).matches[0].start,low);
    const at=text.indexOf('😀');
    await assert.rejects(()=>call('docs.replace',{version:original.version,start:at,end:at+1,expected:'\ud83d',text:''}));
    assert.deepEqual(await get(),original);
    const changed=await call('docs.update',{version:original.version,text:original.text+'!'});
    assert.equal(changed.text,text+'!');
    await assert.rejects(()=>call('docs.update',{version:original.version,text:'\ud800'}));
    await call('docs.replace',{version:changed.version,start:0,end:1,expected:'\ud803',text:'\ud803\ud800'});
    const edited='\ud803\ud800'+text.slice(1)+'!';
    await equalText(edited);
    const bytes=await save(call);
    assert.equal(await textOf(bytes),edited);
    fixtures[host].units={bytes,edited};
  });
  await test('G19-02 inspect CRLF and mixed case',async()=>{
    const id=await group('References');
    await set('  α 😀\n\tObject: '+id+'\t\r\nobject: '+id+'\nObject: prose');
    assert.deepEqual((await call('docs.inspect')).references,[
      {line:2,hash:id,status:'present'},{line:3,hash:id,status:'present'},{line:4,hash:'prose',status:'invalid'}
    ]);
  });
  const path=join(dir,host+'.hash');
  for(const [before,edit] of [['Before','Independent new note'],['Before','Before'],['','']]){
    await test('G19-02 preserve independent edit '+JSON.stringify(edit),async()=>{
      await group('Imported');
      await set('Incoming');
      await writeFile(path,await save(call));
      await reset();
      await set(before);
      await merge(path);
      await equalText(before?before+divider+'Incoming':'Incoming');
      await set(edit);
      for(const action of ['undo','redo','undo','redo']){
        assert.equal((await history(action)).changed,true);
        await equalText(edit);
      }
    });
  }
  const tagged=(hash,id=hash)=>'\ud800Ω'+note(hash,id)+'\ud802\ud803\nObject: bad\udc00';
  for(const mode of ['prose','history','tag12']){
    await test('G19-02 collision '+mode,async()=>{
      const id=await group('Collision');
      const text=mode==='tag12'?tagged(id):mode==='prose'?note(id):'  Object: '+id+'\n ';
      await set(text);
      await writeFile(path,await save(call));
      await merge(path);
      const after=await ids(), imported=after.find(other=>other!==id);
      assert.ok(after.includes(id)&&imported&&after.length===2);
      const combined=text+divider+(mode==='tag12'?tagged(imported,id):mode==='prose'?note(imported,id):'  Object: '+imported+'\n ');
      assert.equal((await get()).text,combined);
      await history('undo');
      assert.deepEqual(await ids(),[id]);
      assert.equal((await get()).text,text);
      await history('redo');
      assert.deepEqual(await ids(),after);
      assert.equal((await get()).text,combined);
      assert.equal(await textOf(await save(call)),combined);
    });
  }
  for(const delta of [-1,0,1]){
    await test('G19-05 merge limit '+delta,async()=>{
      const chunk='β😀';
      await group('Incoming');
      await set(chunk);
      await writeFile(path,await save(call));
      await reset();
      const keep=await group('Keep'), current='a'.repeat(limit-divider.length-chunk.length+delta);
      await set(current);
      await group('Redo');
      await history('undo');
      if(delta>0){
        const before=await get();
        await assert.rejects(()=>merge(path));
        assert.deepEqual(await ids(),[keep]);
        assert.equal((await get()).version,before.version);
        await equalText(current);
        assert.equal((await history('redo')).changed,true);
        await set('short');
        await merge(path);
        await equalText('short'+divider+chunk);
      } else {
        await merge(path);
        assert.equal((await ids()).length,2);
        await equalText(current+divider+chunk);
        await history('undo');
        await equalText(current);
        await history('redo');
        await equalText(current+divider+chunk);
      }
    });
  }
  for(const invalid of [42,'z'.repeat(limit-1)+'😀']){
    await test('G19-05 invalid open '+(typeof invalid==='number'?'type':'length'),async()=>{
      const keep=await group('Keep');
      await set('  retained  ');
      const bytes=await save(call);
      await group('Redo');
      await history('undo');
      const before=await get();
      const malformed=await rewrite(bytes,invalid);
      await assert.rejects(()=>open(call,malformed));
      assert.deepEqual(await ids(),[keep]);
      assert.deepEqual(await get(),before);
      assert.equal((await history('redo')).changed,true);
      await open(call,bytes);
      await equalText(before.text);
    });
  }
}

await mkdir(output,{recursive:true});
const dir=await mkdtemp(join(output,'docs-'));
try {
  for(const [name,start] of Object.entries({web:webHost,desktop:desktopHost})){
    await check(name+' host',async()=>{
      const host=hosts[name]=await start(repoRoot);
      console.log(name,host.adapter);
      if (measuring) console.log('COST',name,JSON.stringify(await cost(host.call)));
      else await replay(name,host.call,dir);
    });
  }
  if (!measuring) for(const from of ['web','desktop'])for(const to of ['web','desktop']){
    await check('G19-02 tag 12 '+from+' -> '+to,async()=>{
      const {call}=hosts[to], {bytes,edited}=fixtures[from].units;
      await call('scene.new');
      await open(call,bytes);
      assert.equal((await call('docs.get')).text,edited);
      assert.equal(await textOf(await save(call)),edited);
    });
    await check('G19-02 '+from+' -> '+to,async()=>{
      const {call}=hosts[to], {id,text,bytes}=fixtures[from];
      await call('scene.new');
      await open(call,bytes);
      const original=await call('docs.get');
      assert.equal(original.text,text);
      assert.equal((await call('scene.inspect')).objects[0].hash,id);
      const start=text.indexOf('😀');
      await call('docs.replace',{start,end:start+2,expected:'😀',text:'Ω',version:original.version});
      const updated=text.replace('😀','Ω');
      await call('scene.create',{type:'group',name:'After open'});
      for(const action of ['undo','redo']){
        assert.equal((await call('edit.history',{action})).changed,true);
        assert.equal((await call('docs.get')).text,updated);
        assert.equal((await call('scene.inspect')).objects.length,action==='undo'?1:2);
      }
      assert.equal(await textOf(await save(call)),updated);
    });
  }
} finally {
  for(const host of Object.values(hosts))await check('close host',host.close);
  await rm(dir,{recursive:true,force:true,maxRetries:3});
}
if(failures.length)throw Error(failures.length+' failures. First: '+JSON.stringify(failures[0]));

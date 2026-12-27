// G11-06. Supply the two throwing public adapters used by document-author-values.
// Existing reservations count toward the saved envelope, outside the replace
// request. Both requests must fit so that only the new envelope can overflow.
import assert from 'node:assert/strict';
import {isDeepStrictEqual} from 'node:util';
import {FrameValue} from './hash-codec-fixture.mjs';
import {guid,history,replace,save,stamp} from './document-author-checks.mjs';
import {authorFile,envelope} from './document-author-fixtures.mjs';
import {editValue,valueRecord} from './document-author-values.mjs';

const limit = 4194304;
const retired = Array.from({length:16},(_,i)=>guid(1001+i));

function input() {
  const items = ['字'.repeat(680000),'語'.repeat(680000)+'x'.repeat(23311),
    Array(10000).fill(0),Array(10000).fill(0.25)];
  const before = valueRecord({item:i=>items[i] ?? null});
  const after = editValue(before);
  const over = {...after,name:after.name+'X'};
  const initial = envelope(1,[before],retired), edited = envelope(2,[after],retired);
  assert.equal(FrameValue.encode(initial).byteLength,limit-13);
  assert.equal(FrameValue.encode(edited).byteLength,limit);
  assert.equal(FrameValue.encode(envelope(2,[over],retired)).byteLength,limit+1);
  return {initial,edited,over};
}

async function check(call,expected,depth,label) {
  const value = await call('authorData.get',{owner:'scene'});
  const {undoDepth,redoDepth} = await history(call,'status');
  assert.deepEqual([undoDepth,redoDepth],depth,label+' history');
  // A retired set can have different iteration order on the two hosts.
  const data = {...value.data,retired:[...value.data.retired].sort()};
  assert.ok(isDeepStrictEqual(data,expected),label+' author data');
  return stamp(value);
}

export async function authorExactEditInterchange(web,desktop) {
  const {initial,edited,over} = input();
  const file = await authorFile({root:initial,groups:[{hash:guid(9999),name:'Marker'}]});
  const hosts = [['Web',web],['EXE',desktop]], results = [];
  for (const [writer,from] of hosts) {
    await from('scene.open',file);
    await check(from,initial,[0,0],writer);
    const first = await save(from);
    for (const [reader,to] of hosts) {
      const label = 'G11-06 exact edit '+writer+' to '+reader;
      await to('scene.open',first);
      const token = await check(to,initial,[0,0],label);
      await replace(to,'scene',edited.records,token);
      await check(to,edited,[1,0],label);
      await history(to,'undo');
      const pending = await check(to,initial,[0,1],label);
      const request = {owner:'scene',expected:pending,records:[over]};
      assert.ok(FrameValue.encode(request).byteLength<limit);
      assert.ok(Buffer.byteLength(JSON.stringify(request))<limit);
      await assert.rejects(to('authorData.replace',request),error=>
        (!error.code || ['INVALID_ARGUMENT','LIMIT_EXCEEDED'].includes(error.code)) &&
        /author.*(?:limit|capacity)/i.test(error.message));
      assert.deepEqual(await check(to,initial,[0,1],label),pending);
      await history(to,'redo');
      await check(to,edited,[1,0],label);
      const second = await save(to);
      await check(to,edited,[1,0],label);
      await from('scene.open',second);
      await check(from,edited,[0,0],label);
      results.push({writer,reader});
      console.log('PASS',label,'4194304, refusal at 4194305, pending Redo and return');
    }
  }
  for (const [,call] of hosts) await call('scene.new');
  return results;
}

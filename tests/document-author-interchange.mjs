import assert from 'node:assert/strict';
import {guid,history,save,stamp} from './document-author-checks.mjs';
import {authorValueInterchange} from './document-author-values.mjs';
import {authorSubsetInterchange} from './document-author-subset.mjs';
import {authorTransferInterchange,authorTransferOrder,authorTransferCost,authorReferenceStorage} from './document-author-transfers.mjs';
import {authorVectorInterchange} from './document-author-vectors.mjs';
import {authorStringOrderInterchange} from './document-author-string-order.mjs';
import {authorNumberTypes} from './document-author-numbers.mjs';
import {authorDictionaryInterchange} from './document-author-dictionary.mjs';
import {authorExactEditInterchange} from './document-author-exact-edit.mjs';
import {authorCapacityInterchange} from './document-author-capacity.mjs';
import {authorBudgetInterchange} from './document-author-budget.mjs';
import {authorReferenceInterchange} from './author-reference-pair.mjs';
import {authorDuplicateRefusal,authorDuplicateRollback,authorLedgerInterchange,
  authorDuplicateGroups,authorFullHistoryRollback,authorBrowserCopy} from './document-author-ledger.mjs';

import {duplicateOrder} from './scene-duplicate-explicit.mjs';
import {authorLinkedInterchange} from './document-linked-history.mjs';

// Independently authored cases use the same throwing adapters and clean scenes.
// A focused run can use --author-only --only=dictionary,stringOrder.
const checks={
  references:authorReferenceInterchange,
  values:authorValueInterchange,
  vectors:authorVectorInterchange,
  numbers:authorNumberTypes,
  stringOrder:(web,native)=>authorStringOrderInterchange(web,native,save),
  dictionary:authorDictionaryInterchange,
  exactEdit:authorExactEditInterchange,
  capacity:authorCapacityInterchange,
  budget:authorBudgetInterchange,
  duplicateRefusal:authorDuplicateRefusal,
  duplicateRollback:authorDuplicateRollback,
  ledger:authorLedgerInterchange,
  duplicateGroups:authorDuplicateGroups,
  duplicateOrder,
  subset:authorSubsetInterchange,
  transfers:authorTransferInterchange,
  transferOrder:authorTransferOrder
};
export async function authorInterchange(web,native,filter,page){
  if(filter==='cost'||filter==='transferCost'){
    const measure=filter==='cost'?authorCost:authorTransferCost;
    return {[filter]:{Web:await measure(web),EXE:await measure(native)}};
  }
  if(filter==='referenceStorage')return {referenceStorage:await authorReferenceStorage(native)};
  if(filter==='fullHistory')return {fullHistory:await authorFullHistoryRollback(web,native)};
  const routes=page?{...checks,browserCopy:()=>authorBrowserCopy(web,page),
    linked:()=>authorLinkedInterchange(web,native,page)}:checks;
  const names=filter?filter.split(','):Object.keys(routes);
  const results={};
  for(const name of names){
    if(!Object.hasOwn(routes,name)||Object.hasOwn(results,name))throw Error('Invalid author check: '+name);
    results[name]=await routes[name](web,native);
  }
  return results;
}

// Opt in with --author-only --only=cost. Run the same sequence on a previous
// release by supplying its public call adapter. Timings include host transport.
export async function authorCost(call,sizes=[1,128],samplesPerSize=10){
  const samples={};
  for(const size of sizes){
    await call('scene.new');
    const read=()=>call('authorData.get',{owner:'scene'});
    let state=await read();
    const block=samples[size]={write:[],noop:[],read:[]};
    for(let revision=0;revision<4+samplesPerSize;revision++){
      const records=Array.from({length:size},(_,i)=>({
        id:guid(i+1),revision:i?0:revision,name:'Text '+i,kind:'source',refs:[],
        payload:{language:'text',text:'Record '+i+' '+(i?0:revision)+' '+'A'.repeat(64)}
      }));
      const write=()=>call('authorData.replace',{owner:'scene',expected:stamp(state),records});
      const start=performance.now();
      state=await write();
      const elapsed=performance.now()-start;
      assert.equal(state.data.revision,revision+1);
      assert.deepEqual(state.data.records,records);
      const repeat=performance.now(),same=await write(),noop=performance.now()-repeat;
      assert.deepEqual(same,state);
      const inspect=performance.now(),value=await read(),get=performance.now()-inspect;
      assert.deepEqual(value,state);
      if(!revision)block.cold=[elapsed,noop,get];
      if(revision>=4){block.write.push(elapsed);block.noop.push(noop);block.read.push(get);}
    }
    await history(call,'undo');
    assert.equal((await read()).data.revision,3+samplesPerSize);
    await history(call,'redo');
    assert.deepEqual((await read()).data,state.data);
  }
  return samples;
}

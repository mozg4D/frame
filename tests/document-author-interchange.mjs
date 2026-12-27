import {save} from './document-author-checks.mjs';
import {authorValueInterchange} from './document-author-values.mjs';
import {authorVectorInterchange} from './document-author-vectors.mjs';
import {authorStringOrderInterchange} from './document-author-string-order.mjs';
import {authorNumberTypes} from './document-author-numbers.mjs';
import {authorDictionaryInterchange} from './document-author-dictionary.mjs';

// Independently authored cases use the same throwing adapters and clean scenes.
// A focused run can use --author-only --only=dictionary,stringOrder.
const checks={
  values:authorValueInterchange,
  vectors:authorVectorInterchange,
  numbers:authorNumberTypes,
  stringOrder:(web,native)=>authorStringOrderInterchange(web,native,save),
  dictionary:authorDictionaryInterchange
};
export async function authorInterchange(web,native,filter){
  const names=filter?filter.split(','):Object.keys(checks);
  const results={};
  for(const name of names){
    if(!Object.hasOwn(checks,name)||Object.hasOwn(results,name))throw Error('Invalid author check: '+name);
    results[name]=await checks[name](web,native);
  }
  return results;
}

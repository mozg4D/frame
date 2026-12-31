import {createHash} from 'node:crypto';
import {gunzipSync} from 'node:zlib';
import {mkdir,readFile,writeFile} from 'node:fs/promises';
import {pathToFileURL} from 'node:url';

export function embeddedCore(html) {
  const payload=html.toString().match(/<script id="frame-core" type="text\/plain">([^<]+)<\/script>/)?.[1];
  if(!payload)throw Error('Missing embedded Frame core');
  const bytes=gunzipSync(Buffer.from(payload,'base64'));
  const digest=createHash('sha256').update(bytes).digest('base64');
  if(!html.includes('<meta name="frame-wasm" content="sha256-'+digest+'">'))throw Error('Stale embedded core');
  return bytes;
}

// Native tooling and CPU fixtures can read the same bytes without a browser.
if (process.argv[1] && import.meta.url===pathToFileURL(process.argv[1]).href) {
  const bytes=embeddedCore(await readFile(new URL('../index.html',import.meta.url)));
  const folder=new URL('../wasm/',import.meta.url);
  await mkdir(folder,{recursive:true});
  await writeFile(new URL('frame-core.wasm',folder),bytes);
  console.log('Extracted Frame core',bytes.length,'bytes');
}

import {createHash} from 'node:crypto';
import {gunzipSync} from 'node:zlib';

export function embeddedCore(html) {
  const payload=html.toString().match(/<script id="frame-core" type="text\/plain">([^<]+)<\/script>/)?.[1];
  if(!payload)throw Error('Missing embedded Frame core');
  const bytes=gunzipSync(Buffer.from(payload,'base64'));
  const digest=createHash('sha256').update(bytes).digest('base64');
  if(!html.includes('<meta name="frame-wasm" content="sha256-'+digest+'">'))throw Error('Stale embedded core');
  return bytes;
}

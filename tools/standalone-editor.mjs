// Build an independent editor. Keep the served index and the Player's
// source identity identical, with no second WASM copy inside an export.
import {createHash} from 'node:crypto';
import {readFile, readdir, writeFile} from 'node:fs/promises';
import {gzipSync} from 'node:zlib';

const root = new URL('../', import.meta.url);
const read = name => readFile(new URL(name, root));
const mime = {
  html:'text/html', wasm:'application/wasm', js:'text/javascript', json:'application/json',
  svg:'image/svg+xml', hash:'application/x-frame-hash', webp:'image/webp'
};
const files = ['index.html', 'wasm/frame-core.wasm', 'frame-icon.svg', 'plugins/index.json', 'plugins/icons.json'];
for (const manifest of JSON.parse(await read('plugins/index.json'))) {
  const dir = 'plugins/' + manifest.slice(0, manifest.lastIndexOf('/') + 1);
  files.push('plugins/' + manifest, dir + 'plugin.js', dir + 'icon.svg');
}
for (const [dir, suffix] of [['models','.hash'], ['textures','.webp']]) {
  for (const file of (await readdir(new URL(dir, root))).sort()) {
    if (file.endsWith(suffix)) files.push(dir + '/' + file);
  }
}

// This bootstrap runs only in Frame.html. Blob URLs stay valid for the
// document's lifetime, including dynamic imports and Save as HTML.
async function openEditor(archive) {
  const base = new URL('.', location.href);
  const urls = new Map();
  let source;
  await Promise.all(archive.map(async ([path, type, chunks]) => {
    const data = chunks.join('');
    const bytes = Uint8Array.fromBase64 ? Uint8Array.fromBase64(data) :
      Uint8Array.from(atob(data), c => c.charCodeAt(0));
    const body = new Blob([bytes]).stream().pipeThrough(new DecompressionStream('gzip'));
    const response = new Response(body, {headers:{'Content-Type':type}});
    if (path === 'index.html') source = await response.text();
    else urls.set(new URL(path, base).href, URL.createObjectURL(await response.blob()));
  }));
  const resource = path => {
    const url = urls.get(new URL(path, base).href);
    if (!url) throw Error('Resource missing from Frame.html: ' + path);
    return url;
  };
  const editor = source.replace('<link rel="manifest" href="./manifest.webmanifest">', '')
    .replace('href="./frame-icon.svg"', 'href="' + resource('frame-icon.svg') + '"');
  document.open();
  window.frameOffline = Object.freeze({source, resource});
  document.write(editor);
  document.close();
}

const archive = [];
for (const path of files) {
  const data = await read(path);
  const type = mime[path.split('.').pop()];
  if (!type) throw Error('Unknown resource type ' + path);
  if (type === 'application/wasm') {
    const digest = createHash('sha256').update(data).digest('base64');
    if (!(await read('index.html')).includes('name="frame-wasm" content="sha256-' + digest + '"'))
      throw Error('Rebuild the matching WASM before packaging');
  }
  archive.push([path, type, gzipSync(data, {level:9}).toString('base64').match(/.{1,8192}/g)]);
}
const html = '<!doctype html>\n<html lang="en"><meta charset="utf-8"><title>Frame</title><body>\n<script>\n(' +
  openEditor.toString() + ')([' + archive.map(row => JSON.stringify(row).replaceAll('<', '\\u003c')).join(',\n') +
  ']).catch(error=>{document.body.textContent=error.message;console.error(error);});\n</script></body></html>\n';
const output = new URL('Frame.html', root);
if (process.argv.includes('--check')) {
  if ((await readFile(output, 'utf8')).replaceAll('\r\n','\n') !== html) throw Error('Stale Frame.html');
} else await writeFile(output, html);
console.log('Frame.html', Buffer.byteLength(html), 'bytes,', files.length, 'embedded resources');

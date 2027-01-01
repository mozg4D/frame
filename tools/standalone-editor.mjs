// Build an independent editor. Keep the served index and the Player's
// source identity identical, with no second WASM copy inside an export.
import {embeddedCore} from './embedded-core.mjs';
import {mkdir, readFile, readdir, writeFile} from 'node:fs/promises';
import {pathToFileURL} from 'node:url';
import {gzipSync} from 'node:zlib';

const root = new URL('../', import.meta.url);
const read = name => readFile(new URL(name, root));
const mime = {
  html:'text/html', js:'text/javascript', json:'application/json',
  font:'application/octet-stream', svg:'image/svg+xml', hash:'application/x-frame-hash', webp:'image/webp'
};

// This bootstrap runs only in the offline editor. Blob URLs stay valid for the
// document's lifetime, including dynamic imports and Save as HTML.
async function openEditor(archive) {
  const base = new URL('.', location.href);
  const urls = new Map(), deferred = new Map();
  function decode(chunks) {
    const data = chunks.join('');
    return Uint8Array.fromBase64 ? Uint8Array.fromBase64(data) :
      Uint8Array.from(atob(data), c => c.charCodeAt(0));
  }
  let source;
  await Promise.all(archive.map(async ([path, type, chunks]) => {
    const href = new URL(path, base).href;
    // Font pages are already compressed. Decode the optional pack only
    // when the first glyph requiring it reaches the editor.
    if (path === 'font') {
      deferred.set(href, {type, chunks});
      return;
    }
    const body = new Blob([decode(chunks)]).stream().pipeThrough(new DecompressionStream('gzip'));
    const response = new Response(body, {headers:{'Content-Type':type}});
    if (path === 'index.html') source = await response.text();
    else urls.set(href, URL.createObjectURL(await response.blob()));
  }));
  const resource = path => {
    const href = new URL(path, base).href;
    if (deferred.has(href)) {
      const {type, chunks} = deferred.get(href);
      urls.set(href, URL.createObjectURL(new Blob([decode(chunks)], {type})));
      deferred.delete(href);
    }
    const url = urls.get(href);
    if (!url) throw Error('Missing offline resource: ' + path);
    return url;
  };
  const editor = source.replace('<link rel="manifest" href="./manifest.webmanifest">', '')
    .replace('href="./frame-icon.svg"', 'href="' + resource('frame-icon.svg') + '"');
  document.open();
  window.frameOffline = Object.freeze({source, resource});
  document.write(editor);
  document.close();
}

export async function writeOfflineEditor(output) {
  const files = ['index.html', 'font', 'frame-icon.svg', 'plugins/index.json', 'plugins/icons.json'];
  for (const manifest of JSON.parse(await read('plugins/index.json'))) {
    const dir = 'plugins/' + manifest.slice(0, manifest.lastIndexOf('/') + 1);
    files.push('plugins/' + manifest, dir + 'plugin.js', dir + 'icon.svg');
  }
  for (const [dir, suffix] of [['models','.hash'], ['textures','.webp']]) {
    for (const file of (await readdir(new URL(dir, root))).sort()) {
      if (file.endsWith(suffix)) files.push(dir + '/' + file);
    }
  }
  const archive = [];
  for (const path of files) {
    const data = await read(path);
    const type = mime[path.split('.').pop()];
    if (!type) throw Error('Unknown resource type ' + path);
    if (path === 'index.html') embeddedCore(data);
    const bytes = path === 'font' ? data : gzipSync(data, {level:9});
    archive.push([path, type, bytes.toString('base64').match(/.{1,8192}/g)]);
  }
  const html = '<!doctype html>\n<html lang="en"><meta charset="utf-8"><title>Frame</title><body>\n<script>\n(' +
    openEditor.toString() + ')([' + archive.map(row => JSON.stringify(row).replaceAll('<', '\\u003c')).join(',\n') +
    ']).catch(error=>{document.body.textContent=error.message;console.error(error);});\n</script></body></html>\n';
  await writeFile(output, html);
  return Buffer.byteLength(html);
}

if (process.argv[1] && pathToFileURL(process.argv[1]).href === import.meta.url) {
  const dir = new URL('native/build/offline/', root);
  await mkdir(dir, {recursive:true});
  const size = await writeOfflineEditor(new URL('index.html',dir));
  console.log('native/build/offline/index.html', size, 'bytes');
}

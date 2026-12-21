// Bump with the visible application version for each published runtime release.
const VERSION='2026 21 dec 19:45',CACHE='frame-native-'+VERSION,ROOT=self.registration.scope;
const SHELL=new URL('index.html',ROOT).href;
const CORE=["index.html","manifest.webmanifest","wasm/frame-core.wasm","frame-icon.svg","frame-icon-192.png","frame-icon-512.png","frame-icon-maskable-512.png","frame-hash-256.png","frame.ico"];
const local=path=>{const url=new URL(path,ROOT);if(url.origin!==self.location.origin||!url.href.startsWith(ROOT))throw Error('Invalid offline resource');return url.href;};
const validShell=html=>html.includes('name="frame-version" content="'+VERSION+'"')&&/<\/html>\s*$/i.test(html);
const escapeAttr=s=>s.replace(/&/g,'&amp;').replace(/"/g,'&quot;').replace(/</g,'&lt;').replace(/>/g,'&gt;');
async function download(url,integrity){const response=await fetch(url,{cache:'no-store',integrity});if(!response.ok)throw Error('Offline resource HTTP '+response.status);return response;}
async function cacheShell(cache){
  const response=await download(SHELL),html=await response.clone().text();
  if(!validShell(html))throw Error('Frame release mismatch');
  await cache.put(SHELL,response);return cache.match(SHELL);
}
async function readCachedShell(cache){
  const cached=await cache.match(SHELL);
  if(cached){
    const html=await cached.clone().text();
    if(validShell(html))return cached;
    await cache.delete(SHELL);
  }
  return cacheShell(cache);
}
const popupShells=new Map();
async function popupDocument(kind){
  if(!popupShells.has(kind)){
    const cache=await caches.open(CACHE),response=await readCachedShell(cache),html=await response.text();
    const block=id=>{const source=html.match(new RegExp('<script id="'+id+'" type="text/plain">([\\s\\S]*?)<\\/script>'))?.[1];if(!source)throw Error('Missing embedded popup '+id);return source;};
    let source=block('frame-'+kind+'-shell').replace('<head>','<head><base href="'+escapeAttr(ROOT)+'">'),script='';
    if(kind==='documentation'||kind==='uvedit'){
      const extract=(start,end)=>{const a=html.indexOf(start),b=html.indexOf(end,a);if(a<0||b<a)throw Error('Missing embedded popup helper');return html.slice(a,b).trim();};
      const codec=extract('function createFrameHashCodec(){','const FrameHash=createFrameHashCodec();'),geometry=extract('function createFrameDocumentationGeometry(','// Documentation popup host.');
      script=kind==='documentation'
        ?codec+'\nconst FrameValue=createFrameHashCodec().values;const {installDocumentationGeometry}=('+geometry+')();\n'+block('frame-documentation-editor')
        :codec+'\nconst FrameValue=createFrameHashCodec().values;const {installDocumentationGeometry}=('+geometry+')("frame-uvedit-window-v1");\n'+block('frame-uvedit-viewer');
    }else if(kind==='control')script="window.opener?.postMessage({type:'frame-control-ready'},location.origin);window.addEventListener('pagehide',()=>window.opener?.postMessage({type:'frame-control-leaving'},location.origin));";
    if(script)source=source.replace('</body>','<script type="module">'+script.replace(/<\/script/gi,'<\\/script')+'<'+'/script></body>');
    popupShells.set(kind,source);
  }
  return new Response(popupShells.get(kind),{headers:{'Content-Type':'text/html; charset=utf-8','Cache-Control':'no-store'}});
}
self.addEventListener('install',event=>event.waitUntil((async()=>{
  const cache=await caches.open(CACHE);
  // Installation is atomic: an offline client retains its previous complete shell.
  const response=await download(SHELL),html=await response.clone().text();
  if(!html.includes('name="frame-version" content="'+VERSION+'"')||!/<\/html>\s*$/i.test(html))throw Error('Frame release mismatch');
  const integrity=html.match(/<meta name="frame-wasm" content="(sha256-[^"]+)">/)?.[1];
  if(!integrity)throw Error('Missing Frame core integrity');
  await Promise.all(CORE.filter(path=>path!=='index.html').map(async path=>{
    const url=local(path);await cache.put(url,await download(url,path==='wasm/frame-core.wasm'?integrity:undefined));
  }));
  // Pre-warm the shared plugin icon manifest and tiny SVG icons (non-CORE so offline startup never fails with ERR_FAILED, BUG-C027).
  try{
    const iconsUrl=local('plugins/icons.json'),iconsRes=await download(iconsUrl);
    const rows=await iconsRes.clone().json();
    await cache.put(iconsUrl,iconsRes);
    if(Array.isArray(rows))await Promise.all(rows.map(async row=>{
      if(!row||typeof row.icon!=='string'||!row.icon.endsWith('.svg'))return;
      const u=local('plugins/'+row.icon);await cache.put(u,await download(u));
    }));
  }catch{}
  await cache.put(SHELL,response);await self.skipWaiting();
})()));
self.addEventListener('activate',event=>event.waitUntil((async()=>{
  await self.clients.claim();
  // Only Frame shell caches are retired; document/clipboard/user storage is untouched.
  for(const key of await caches.keys())if(key!==CACHE&&(key.startsWith('frame-native-')||key.startsWith('frame-shell-')||key==='frame-assets-v1'))await caches.delete(key);
  for(const client of await self.clients.matchAll({type:'window'}))client.postMessage({type:'FRAME_UPDATE_READY',version:VERSION});
})()));
self.addEventListener('message',event=>{if(event.data?.type==='FRAME_GET_VERSION')event.source?.postMessage({type:'FRAME_UPDATE_READY',version:VERSION});});
self.addEventListener('fetch',event=>{
  const request=event.request,url=new URL(request.url);url.hash='';if(request.method!=='GET'||url.origin!==self.location.origin||!url.href.startsWith(ROOT))return;
  if(request.headers.get('X-Frame-Source')==='1'){event.respondWith(fetch(request));return;}
  const launch=url.pathname===new URL(ROOT).pathname||url.pathname===new URL(SHELL).pathname;
  const popup=url.searchParams.get('frame-window');
  if(request.mode==='navigate'&&launch&&['viewport','documentation','control','uvedit'].includes(popup)){event.respondWith(popupDocument(popup));return;}
  if(request.mode==='navigate'&&launch){event.respondWith((async()=>{const cache=await caches.open(CACHE);return readCachedShell(cache);})());return;}
  // Models and scenes remain ordinary files; only application resources and visited textures cache.
  const resource=CORE.some(p=>url.href===local(p))||['plugins/','models/','textures/','wasm/'].some(p=>url.href.startsWith(local(p)));
  if(!resource)return;
  event.respondWith((async()=>{const cache=await caches.open(CACHE),cached=await cache.match(request);if(cached)return cached;const response=await download(request);try{await cache.put(request,response.clone());}catch{}return response;})());
});

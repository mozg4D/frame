export async function checkPluginTab(page,check){
  check('Plugins tab follows Textures',await page.evaluate(()=>document.querySelector('#tabTextures').nextElementSibling?.id==='tabPlugins'));
  const tab=page.locator('#tabPlugins');
  // FrameDock composites the icon onto the WebGPU dock. Inspect the actual pixels over the hit target.
  const png=await tab.screenshot({scale:'css'});
  const icon=await tab.evaluate(async (button,image)=>{
    const bitmap=await createImageBitmap(new Blob([Uint8Array.from(image)],{type:'image/png'}));
    const {width,height}=bitmap,ctx=new OffscreenCanvas(width,height).getContext('2d');
    ctx.drawImage(bitmap,0,0);bitmap.close();
    const bytes=ctx.getImageData(0,0,width,height).data;
    const pixel=(x,y)=>Array.from(bytes.slice((y*width+x)*4,(y*width+x+1)*4));
    const patch=(x,y)=>Array.from({length:81},(_,i)=>pixel(x+i%9,y+Math.floor(i/9)));
    const square=pixel(9,9),plus=pixel(22,22),background=pixel(18,18);
    const same=(a,b)=>a.every((v,i)=>v===b[i]);
    return {width,height,transform:getComputedStyle(button).transform,square,plus,background,
      squares:[[5,5],[18,5],[5,18]].every(([x,y])=>patch(x,y).every(p=>same(p,square))&&
        [[-1,4],[9,4],[4,-1],[4,9]].every(([u,v])=>same(pixel(x+u,y+v),background))),
      cross:patch(18,18).every((p,i)=>same(p,i%9===4||Math.floor(i/9)===4?plus:background))};
  },Array.from(png));
  check('Plugins tab renders at its native 32 pixel size',icon.width===32&&icon.height===32&&icon.transform==='none',icon);
  check('Three nine-pixel squares have uniform opaque muted color',icon.squares&&icon.square[0]>icon.background[0]&&icon.square[0]<156&&icon.square[3]===255,icon);
  check('The rendered plus has equal arms and a crisp one-pixel stroke',icon.cross&&icon.plus[0]>icon.square[0]&&icon.plus[3]===255,icon);
}

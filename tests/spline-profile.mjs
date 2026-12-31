export function profile(K,rings,orientation){
 const data=K.createSplineData();for(let r=0;r<rings.length;r++){
  const [x,y,size,sides=4]=rings[r],sequence=K.addSplineSequence(data,true);
  const points=sides===4?[[x-size,y-size,0],[x+size,y-size,0],[x+size,y+size,0],[x-size,y+size,0]]:Array.from({length:sides},(_,i)=>[x+size*Math.cos(2*Math.PI*i/sides),y+size*Math.sin(2*Math.PI*i/sides),0]);
  if(orientation==='reverse'||orientation==='mixed'&&r%2)points.reverse();
  const ids=points.map(p=>K.addSplineVertex(data,p));for(let i=0;i<ids.length;i++)K.addSplineSegment(data,sequence,ids[i],ids[(i+1)%ids.length]);
 }return data;
}

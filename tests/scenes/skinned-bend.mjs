// A binary GLB 2.0 with a two-joint skinned limb and a 90-degree bend.
export function buildSkinnedBendGLB(){
  // Simple 2-segment vertical bar from y=0..0.2m (0..200mm in Frame!)
  // Vertices at y=0 (joint 0), y=0.1 (50/50 joint 0/1), y=0.2 (joint 1)
  const pos=new Float32Array([
    -0.02,0,-0.02,  0.02,0,-0.02,  0.02,0,0.02,  -0.02,0,0.02,
    -0.02,0.1,-0.02, 0.02,0.1,-0.02, 0.02,0.1,0.02, -0.02,0.1,0.02,
    -0.02,0.2,-0.02, 0.02,0.2,-0.02, 0.02,0.2,0.02, -0.02,0.2,0.02
  ]);
  const idx=new Uint16Array([
    0,1,5, 0,5,4,  1,2,6, 1,6,5,  2,3,7, 2,7,6,  3,0,4, 3,4,7,
    4,5,9, 4,9,8,  5,6,10,5,10,9, 6,7,11,6,11,10,7,4,8, 7,8,11,
    8,9,10, 8,10,11
  ]);
  const joints=new Uint16Array(12*4);
  const weights=new Float32Array(12*4);
  for(let i=0;i<12;i++){
    if(i<4){joints[i*4]=0;weights[i*4]=1;}
    else if(i<8){joints[i*4]=0;joints[i*4+1]=1;weights[i*4]=0.5;weights[i*4+1]=0.5;}
    else{joints[i*4]=1;weights[i*4]=1;}
  }
  // Inverse bind matrices: Joint 0 at (0,0,0), Joint 1 at (0,0.1,0)
  const ibms=new Float32Array([
    1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1,
    1,0,0,0, 0,1,0,0, 0,0,1,0, 0,-0.1,0,1
  ]);
  // Animation: Joint 1 rotates 90 deg around Z from t=0 to t=1.0
  const times=new Float32Array([0,1]);
  const s45=Math.sin(Math.PI/4),c45=Math.cos(Math.PI/4);
  const rots=new Float32Array([0,0,0,1, 0,0,s45,c45]);

  const chunks=[pos,idx,joints,weights,ibms,times,rots];
  const views=[];let byteOffset=0;
  for(const arr of chunks){
    const pad=(4-(byteOffset%4))%4;byteOffset+=pad;
    views.push({buffer:0,byteOffset,byteLength:arr.byteLength});
    byteOffset+=arr.byteLength;
  }
  const bin=new Uint8Array(byteOffset+((4-(byteOffset%4))%4));
  for(let i=0;i<chunks.length;i++)bin.set(new Uint8Array(chunks[i].buffer),views[i].byteOffset);

  const doc={
    asset:{version:'2.0'},
    scene:0,
    scenes:[{nodes:[0,1]}],
    nodes:[
      {name:'SkinnedLimb',mesh:0,skin:0},
      {name:'BoneRoot',translation:[0,0,0],children:[2]},
      {name:'BoneTip',translation:[0,0.1,0]}
    ],
    skins:[{name:'LimbSkin',joints:[1,2],inverseBindMatrices:4}],
    animations:[{
      name:'Bend90',
      samplers:[{input:5,output:6,interpolation:'LINEAR'}],
      channels:[{sampler:0,target:{node:2,path:'rotation'}}]
    }],
    meshes:[{name:'LimbMesh',primitives:[{attributes:{POSITION:0,JOINTS_0:2,WEIGHTS_0:3},indices:1}]}],
    buffers:[{byteLength:bin.byteLength}],
    bufferViews:views,
    accessors:[
      {bufferView:0,componentType:5126,count:12,type:'VEC3',min:[-0.02,0,-0.02],max:[0.02,0.2,0.02]},
      {bufferView:1,componentType:5123,count:idx.length,type:'SCALAR'},
      {bufferView:2,componentType:5123,count:12,type:'VEC4'},
      {bufferView:3,componentType:5126,count:12,type:'VEC4'},
      {bufferView:4,componentType:5126,count:2,type:'MAT4'},
      {bufferView:5,componentType:5126,count:2,type:'SCALAR',min:[0],max:[1]},
      {bufferView:6,componentType:5126,count:2,type:'VEC4'}
    ]
  };
  const jsonBytes=new TextEncoder().encode(JSON.stringify(doc));
  const jsonPad=(4-(jsonBytes.length%4))%4;
  const total=12+8+jsonBytes.length+jsonPad+8+bin.byteLength;
  const out=new Uint8Array(total),dv=new DataView(out.buffer);
  dv.setUint32(0,0x46546c67,true);dv.setUint32(4,2,true);dv.setUint32(8,total,true);
  dv.setUint32(12,jsonBytes.length+jsonPad,true);dv.setUint32(16,0x4e4f534a,true);
  out.set(jsonBytes,20);for(let i=0;i<jsonPad;i++)out[20+jsonBytes.length+i]=0x20;
  const binOff=20+jsonBytes.length+jsonPad;
  dv.setUint32(binOff,bin.byteLength,true);dv.setUint32(binOff+4,0x004e4942,true);
  out.set(bin,binOff+8);
  return btoa(String.fromCharCode(...out));
}

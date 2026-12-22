// Indexed box centered on X/Z with its base at Y = 0. Corner IDs are used by picking tests.
export const box=(x=40,y=30,z=40)=>({vertices:[-x/2,0,-z/2,x/2,0,-z/2,x/2,y,-z/2,-x/2,y,-z/2,-x/2,0,z/2,x/2,0,z/2,x/2,y,z/2,-x/2,y,z/2],indices:[0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5]});

# Zero Engine render benchmark arena: one big open room, 120 monsters, no vis help.
import sys
def box(x0,y0,z0,x1,y1,z1,tex):
    f=lambda a,b,c: "( %d %d %d ) ( %d %d %d ) ( %d %d %d ) %s 0 0 0 1 1\n"%(*a,*b,*c,tex)
    return ("{\n"+f((x0,0,0),(x0,1,0),(x0,0,1))+f((x1,0,0),(x1,0,1),(x1,1,0))
      +f((0,y0,0),(0,y0,1),(1,y0,0))+f((0,y1,0),(1,y1,0),(0,y1,1))
      +f((0,0,z0),(1,0,z0),(0,1,z0))+f((0,0,z1),(0,1,z1),(1,0,z1))+"}\n")
S,H,T=1536,640,32
out=['{\n"classname" "worldspawn"\n"wad" "qzero_e1m2.wad"\n"message" "Zero Bench Arena"\n"_minlight" "40"\n']
out.append(box(-S-T,-S-T,-T,S+T,S+T,0,"asphalt"))
out.append(box(-S-T,-S-T,H,S+T,S+T,H+T,"pit_conc"))
out.append(box(-S-T,-S-T,0,-S,S+T,H,"brick_dk"))
out.append(box(S,-S-T,0,S+T,S+T,H,"brick_dk"))
out.append(box(-S,-S-T,0,S,-S,H,"brick_dk"))
out.append(box(-S,S,0,S,S+T,H,"brick_dk"))
# a few low crates so the scene is not a pure empty box
for i,(x,y) in enumerate([(-600,-600),(600,-600),(-600,600),(600,600),(0,900),(0,-900)]):
    out.append(box(x-64,y-64,0,x+64,y+64,128,"container_r" if i%2 else "container_b"))
out.append('}\n')
out.append('{\n"classname" "info_player_start"\n"origin" "0 -1300 24"\n"angle" "90"\n}\n')
kinds=["monster_ogre","monster_knight","monster_army","monster_dog","monster_zombie","monster_wizard"]
n=0
for gy in range(10):
    for gx in range(12):
        x=-1320+gx*240; y=-900+gy*230
        if abs(x)<200 and abs(y)<200: continue
        z=24 if kinds[n%6]!="monster_wizard" else 160
        out.append('{\n"classname" "%s"\n"origin" "%d %d %d"\n"angle" "270"\n"spawnflags" "0"\n}\n'%(kinds[n%6],x,y,z))
        n+=1
for gx in range(-2,3):
    for gy in range(-2,3):
        out.append('{\n"classname" "light"\n"origin" "%d %d %d"\n"light" "400"\n}\n'%(gx*640,gy*640,560))
open(sys.argv[1],'w').write(''.join(out))
print(n,"monsters")

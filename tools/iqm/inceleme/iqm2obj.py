"""IQM -> OBJ, posed exactly like the engine: frame pose -> global joint matrices ->
skin = global * inverse(bind global), 4 weights per vertex. Usage:
    py -3 iqm2obj.py model.iqm out.obj [sequence] [frame]"""
import struct, sys, math

def quat_mat(q, t, s):
    x, y, z, w = q
    n = math.sqrt(x*x + y*y + z*z + w*w) or 1.0
    x, y, z, w = x/n, y/n, z/n, w/n
    m = [[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
         [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
         [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]]
    return [[m[r][0]*s[0], m[r][1]*s[1], m[r][2]*s[2], t[r]] for r in range(3)]

def mul(a, b):
    return [[sum(a[r][k]*b[k][c] for k in range(3)) + (a[r][3] if c == 3 else 0) for c in range(4)] for r in range(3)]

def inv(m):
    r = [[m[c][rr] for c in range(3)] for rr in range(3)]  # transpose of 3x3 (assumes no shear)
    # general 3x3 inverse for scale
    a = [row[:3] for row in m]
    det = (a[0][0]*(a[1][1]*a[2][2]-a[1][2]*a[2][1]) - a[0][1]*(a[1][0]*a[2][2]-a[1][2]*a[2][0])
           + a[0][2]*(a[1][0]*a[2][1]-a[1][1]*a[2][0]))
    ia = [[(a[1][1]*a[2][2]-a[1][2]*a[2][1])/det, (a[0][2]*a[2][1]-a[0][1]*a[2][2])/det, (a[0][1]*a[1][2]-a[0][2]*a[1][1])/det],
          [(a[1][2]*a[2][0]-a[1][0]*a[2][2])/det, (a[0][0]*a[2][2]-a[0][2]*a[2][0])/det, (a[0][2]*a[1][0]-a[0][0]*a[1][2])/det],
          [(a[1][0]*a[2][1]-a[1][1]*a[2][0])/det, (a[0][1]*a[2][0]-a[0][0]*a[2][1])/det, (a[0][0]*a[1][1]-a[0][1]*a[1][0])/det]]
    t = [m[0][3], m[1][3], m[2][3]]
    return [[ia[r][0], ia[r][1], ia[r][2], -sum(ia[r][k]*t[k] for k in range(3))] for r in range(3)]

d = open(sys.argv[1], 'rb').read()
f = struct.unpack_from('<16s27I', d, 0)[1:]
names = ['version','filesize','flags','num_text','ofs_text','num_meshes','ofs_meshes','num_va','num_vertexes','ofs_va','num_tri','ofs_tri','ofs_adj','num_joints','ofs_joints','num_poses','ofs_poses','num_anims','ofs_anims','num_frames','num_fc','ofs_frames','ofs_bounds','num_comment','ofs_comment','num_ext','ofs_ext']
H = dict(zip(names, f)); nv = H['num_vertexes']
txt = d[H['ofs_text']:H['ofs_text']+H['num_text']]
nm = lambda o: txt[o:txt.index(b'\0', o)].decode()
A = {}
for i in range(H['num_va']):
    typ, fl, fmt, size, ofs = struct.unpack_from('<5I', d, H['ofs_va']+i*20)
    if fmt == 7: A[typ] = [struct.unpack_from('<%df' % size, d, ofs+j*4*size) for j in range(nv)]
    if fmt == 1: A[typ] = [struct.unpack_from('<4B', d, ofs+j*4) for j in range(nv)]
P, UV, BI, BW = A[0], A[1], A[4], A[5]
tris = [struct.unpack_from('<3I', d, H['ofs_tri']+i*12) for i in range(H['num_tri'])]
joints = []
for i in range(H['num_joints']):
    v = struct.unpack_from('<Ii10f', d, H['ofs_joints']+i*48)
    joints.append((nm(v[0]), v[1], v[2:5], v[5:9], v[9:12]))
bindg = []
for name, parent, t, q, s in joints:
    m = quat_mat(q, t, s)
    bindg.append(mul(bindg[parent], m) if parent >= 0 else m)
invbind = [inv(m) for m in bindg]
poses = []
for i in range(H['num_poses']):
    parent, mask = struct.unpack_from('<iI', d, H['ofs_poses']+i*88)
    poses.append((parent, mask, struct.unpack_from('<10f', d, H['ofs_poses']+i*88+8), struct.unpack_from('<10f', d, H['ofs_poses']+i*88+48)))
frames = struct.unpack_from('<%dH' % (H['num_frames']*H['num_fc']), d, H['ofs_frames'])
seqs = {}
for i in range(H['num_anims']):
    n, first, cnt, fr, fl = struct.unpack_from('<IIIfI', d, H['ofs_anims']+i*20)
    seqs[nm(n)] = (first, cnt)
seq = sys.argv[3] if len(sys.argv) > 3 else 'idle'
fi = int(sys.argv[4]) if len(sys.argv) > 4 else 0
first, cnt = seqs[seq]; frame = first + min(fi, cnt-1)
k = frame * H['num_fc']; glob = []
for j, (parent, mask, off, sc) in enumerate(poses):
    ch = []
    for c in range(10):
        x = off[c]
        if mask & (1 << c): x += frames[k]*sc[c]; k += 1
        ch.append(x)
    m = quat_mat(ch[3:7], ch[0:3], ch[7:10])
    glob.append(mul(glob[parent], m) if parent >= 0 else m)
skin = [mul(glob[j], invbind[j]) for j in range(len(glob))]
with open(sys.argv[2], 'w') as o:
    o.write('# %s %s frame %d\n' % (sys.argv[1], seq, fi))
    for v in range(nv):
        x = [0.0, 0.0, 0.0]
        for b, w in zip(BI[v], BW[v]):
            if not w: continue
            m = skin[b]; p = P[v]
            for r in range(3): x[r] += w/255.0 * (m[r][0]*p[0] + m[r][1]*p[1] + m[r][2]*p[2] + m[r][3])
        o.write('v %f %f %f\n' % tuple(x))
    for v in range(nv): o.write('vt %f %f\n' % (UV[v][0], 1.0 - UV[v][1]))
    # IQM triangles are clockwise; OBJ wants counter-clockwise front faces
    for a, b, c in tris: o.write('f %d/%d %d/%d %d/%d\n' % (a+1, a+1, c+1, c+1, b+1, b+1))
print('wrote', sys.argv[2], seq, fi, 'joints', [j[0] for j in joints])

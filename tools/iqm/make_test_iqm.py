"""Write small IQM v2 test models for the Zero Engine skeletal renderer (Claude).
IQM is a public-domain format (Lee Salzman); this writer follows the published layout.
Model: a 3-joint 'tentacle' cylinder standing on +Z, two animations."""
import math, struct, sys

def quat_axis(ax, deg):
    h = math.radians(deg) / 2; s = math.sin(h)
    return (ax[0]*s, ax[1]*s, ax[2]*s, math.cos(h))

def build(path):
    seg, rings, R, H = 12, 9, 6.0, 48.0
    pos, nrm, uv, bidx, bw = [], [], [], [], []
    joint_z = [0.0, 16.0, 32.0]
    for r in range(rings):
        z = H * r / (rings - 1)
        # weight between two nearest joints
        if z <= 16: j0, j1, t = 0, 1, z / 16
        elif z <= 32: j0, j1, t = 1, 2, (z - 16) / 16
        else: j0, j1, t = 2, 2, 0.0
        for s in range(seg + 1):
            a = 2 * math.pi * s / seg
            pos.append((R*math.cos(a), R*math.sin(a), z)); nrm.append((math.cos(a), math.sin(a), 0))
            uv.append((s / seg, 1 - r / (rings - 1)))
            w1 = int(round(t * 255)); w0 = 255 - w1
            bidx.append((j0, j1, 0, 0)); bw.append((w0, w1, 0, 0))
    tris = []
    for r in range(rings - 1):
        for s in range(seg):
            a = r*(seg+1)+s; b = a+1; c = a+seg+1; d = c+1
            tris += [(a, c, b), (b, c, d)]   # counter-clockwise seen from outside
    joints = [(-1, (0,0,0)), (0, (0,0,16)), (1, (0,0,16))]   # parent, local translate
    anims = {'idle': (10.0, 1, 8), 'bend': (10.0, 1, 10)}
    frames = []   # list of per-joint (t, q, s)
    for name, (fps, loop, n) in anims.items():
        for f in range(n):
            ph = 2*math.pi*f/n
            fr = []
            for ji, (par, tr) in enumerate(joints):
                if name == 'idle': ang = 8*math.sin(ph) if ji else 0
                else: ang = (35*(0.5-0.5*math.cos(ph))) if ji else 0
                q = quat_axis((1,0,0), ang)
                fr.append((tr, q, (1,1,1)))
            frames.append(fr)
    # ---- text
    text = b'\0'
    def addtext(s):
        nonlocal text
        o = len(text); text += s.encode() + b'\0'; return o
    mesh_name = addtext('body'); mat = addtext('tentacle')
    jn = [addtext(n) for n in ('root', 'mid', 'top')]
    an = {k: addtext(k) for k in anims}
    nv, nt, nj = len(pos), len(tris), len(joints)
    # channels: 10 per joint, all animated
    nfc = nj * 10
    chan = []   # per joint list of 10 (min,max)
    for ji in range(nj):
        vals = [[] for _ in range(10)]
        for fr in frames:
            t, q, s = fr[ji]; v = list(t)+list(q)+list(s)
            for c in range(10): vals[c].append(v[c])
        chan.append([(min(v), max(v)) for v in vals])
    # ---- layout
    hdr_size = 124
    blob = bytearray()
    def place(b):
        nonlocal blob
        while (hdr_size + len(blob)) % 4: blob += b'\0'
        o = hdr_size + len(blob); blob += b; return o
    ofs_text = place(text)
    ofs_meshes = place(struct.pack('<6I', mesh_name, mat, 0, nv, 0, nt))
    va = [(0, 7, 3, b''.join(struct.pack('<3f', *p) for p in pos)),
          (1, 7, 2, b''.join(struct.pack('<2f', *t) for t in uv)),
          (2, 7, 3, b''.join(struct.pack('<3f', *n) for n in nrm)),
          (4, 1, 4, b''.join(struct.pack('<4B', *b) for b in bidx)),
          (5, 1, 4, b''.join(struct.pack('<4B', *w) for w in bw))]
    va_ofs = [place(d) for (_, _, _, d) in va]
    ofs_va = place(b''.join(struct.pack('<5I', typ, 0, fmt, size, o) for (typ, fmt, size, _), o in zip(va, va_ofs)))
    ofs_tris = place(b''.join(struct.pack('<3I', *t) for t in tris))
    jb = b''
    for (par, tr), n in zip(joints, jn):
        jb += struct.pack('<Ii3f4f3f', n, par, *tr, 0, 0, 0, 1, 1, 1, 1)
    ofs_joints = place(jb)
    pb = b''
    for ji, (par, _) in enumerate(joints):
        offs = [c[0] for c in chan[ji]]; scales = [(c[1]-c[0])/65535.0 for c in chan[ji]]
        pb += struct.pack('<iI10f10f', par, 0x3FF, *offs, *scales)
    ofs_poses = place(pb)
    ab = b''; first = 0
    for k, (fps, loop, n) in anims.items():
        ab += struct.pack('<3IfI', an[k], first, n, fps, loop); first += n
    ofs_anims = place(ab)
    fb = b''
    for fr in frames:
        for ji in range(nj):
            t, q, s = fr[ji]; v = list(t)+list(q)+list(s)
            for c in range(10):
                lo, hi = chan[ji][c]; sc = (hi-lo)/65535.0
                fb += struct.pack('<H', 0 if sc == 0 else int(round((v[c]-lo)/sc)))
    ofs_frames = place(fb)
    total = hdr_size + len(blob)
    hdr = b'INTERQUAKEMODEL\0' + struct.pack('<27I', 2, total, 0,
        len(text), ofs_text, 1, ofs_meshes, len(va), nv, ofs_va, nt, ofs_tris, 0,
        nj, ofs_joints, nj, ofs_poses, len(anims), ofs_anims, len(frames), nfc, ofs_frames, 0,
        0, 0, 0, 0)
    assert len(hdr) == hdr_size
    open(path, 'wb').write(hdr + bytes(blob))
    # skin: 64x64 stripes TGA (engine loads tga without extra code)
    w = h = 64
    px = bytearray()
    for y in range(h):
        for x in range(w):
            c = (40, 160, 90) if ((y // 8) % 2) else (200, 200, 60)
            if (x // 8) % 2: c = tuple(int(v*0.7) for v in c)
            px += bytes((c[2], c[1], c[0], 255))
    tga = struct.pack('<BBBHHBHHHHBB', 0, 0, 2, 0, 0, 0, 0, 0, w, h, 32, 8) + bytes(px)
    open(path.rsplit('/', 1)[0] + '/tentacle.tga', 'wb').write(tga)
    print('wrote', path, nv, 'verts', nt, 'tris', nj, 'joints', len(frames), 'frames')

if __name__ == '__main__':
    build(sys.argv[1] if len(sys.argv) > 1 else 'tentacle.iqm')

#!/usr/bin/env python3
"""Tests for zcook_iqm.py / preview_iqm.py. Run: python test_zcook_iqm.py   (exit code 1 on failure)

Standard library only. Uses tools/iqm/soldier/soldier.iqm and tools/iqm/robot.iqm with their
.zsk files and the independent validator tools/iqm/soldier/iqm_check.py. If a C compiler is on
PATH the cooked files are also loaded through the engine's own Quake/zero_skel.c.
"""
import importlib.util
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import zcook_iqm as zc  # noqa: E402
import preview_iqm  # noqa: E402

_spec = importlib.util.spec_from_file_location('iqm_check', os.path.join(TOOLS, 'iqm', 'soldier', 'iqm_check.py'))
iqm_check = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(iqm_check)

MODELS = {'soldier': os.path.join(TOOLS, 'iqm', 'soldier', 'soldier.iqm'), 'robot': os.path.join(TOOLS, 'iqm', 'robot.iqm')}
RUNG0 = zc.RUNGS[0]
passed = failed = 0
TMP = tempfile.mkdtemp(prefix='zcook_test_')


def check(name, ok, detail=''):
    global passed, failed
    if ok:
        passed += 1
    else:
        failed += 1
        print('  FAIL: %s %s' % (name, detail))
    return ok


def load(name):
    with open(MODELS[name], 'rb') as f:
        data = f.read()
    with open(os.path.splitext(MODELS[name])[0] + '.zsk', 'r', encoding='utf-8', newline='') as f:
        return data, f.read()


def save(tag, data, zsk):
    path = os.path.join(TMP, tag + '.iqm')
    with open(path, 'wb') as f:
        f.write(data)
    with open(os.path.splitext(path)[0] + '.zsk', 'w', encoding='utf-8', newline='') as f:
        f.write(zsk)
    return path


# ---------------------------------------------------------------- independent helpers

def quat_matrix(ch):
    """(3x3 rows, translation) of an IQM channel set; written separately from the cooker."""
    tx, ty, tz, x, y, z, w, sx, sy, sz = ch
    n = math.sqrt(x * x + y * y + z * z + w * w)
    x, y, z, w = x / n, y / n, z / n, w / n
    rows = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
            [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
            [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
    return [[rows[r][0] * sx, rows[r][1] * sy, rows[r][2] * sz] for r in range(3)], [tx, ty, tz]


def compose(a, b):
    ra, ta = a
    rb, tb = b
    r = [[sum(ra[i][k] * rb[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    return r, [sum(ra[i][k] * tb[k] for k in range(3)) + ta[i] for i in range(3)]


def invert(a):
    r, t = a
    det = (r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0])
           + r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]))
    inv = [[(r[(j + 1) % 3][(i + 1) % 3] * r[(j + 2) % 3][(i + 2) % 3]
             - r[(j + 1) % 3][(i + 2) % 3] * r[(j + 2) % 3][(i + 1) % 3]) / det for j in range(3)] for i in range(3)]
    return inv, [-sum(inv[i][k] * t[k] for k in range(3)) for i in range(3)]


def decode_frame(m, frame):
    out, used = [], 0
    for p in m.poses:
        ch = list(p['offsets'])
        for c in range(10):
            if p['mask'] & (1 << c):
                ch[c] += m.frames[frame][used] * p['scales'][c]
                used += 1
        out.append(ch)
    return out


def skeleton(m, channels):
    world = []
    for j, ch in zip(m.joints, channels):
        local = quat_matrix(ch)
        world.append(compose(world[j['parent']], local) if j['parent'] >= 0 else local)
    return world


def f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def sequences(m, zsk):
    """name -> dict(first, num, fps, loop) as the engine ends up with them: IQM anim record,
    then overridden by the .zsk sequence line (fps read as float32, loop only if the token is there)."""
    out = {a['name']: dict(first=a['first'], num=a['num'], fps=f32(a['fps']), loop=bool(a['flags'] & 1)) for a in m.anims}
    for tok in zsk_lines(zsk, 'sequence'):
        out[tok[1]].update(fps=f32(float(tok[3])), loop='loop' in tok[4:])
    return out


def engine_duration(seq):
    """Loop: period num / fps (ZS_EvalAnim fmod, zskel_eval_pose). One-shot: the last frame is
    reached at (num - 1) / fps (clamp in ZS_EvalAnim / zskel_eval_pose)."""
    return seq['num'] / seq['fps'] if seq['loop'] else (seq['num'] - 1) / seq['fps']


def engine_handoff(seq, ragdoll_frame):
    """ZR_HandoffTime (r_skel.c)."""
    default = min(0.55, 0.27 * seq['num'] / seq['fps'])
    return default if ragdoll_frame is None else min(default, ragdoll_frame / seq['fps'])


def eval_anim(m, seq, time):
    """ZS_EvalAnim: local channel sets of every joint at `time` seconds."""
    f = time * seq['fps']
    if seq['loop']:
        f = math.fmod(f, seq['num'])
        f0 = int(f)
        f1 = (f0 + 1) % seq['num']
    else:
        f = max(0.0, min(f, seq['num'] - 1))
        f0 = int(f)
        f1 = min(f0 + 1, seq['num'] - 1)
    t = f - f0
    a, b = decode_frame(m, seq['first'] + f0), decode_frame(m, seq['first'] + f1)
    out = []
    for x, y in zip(a, b):
        sign = -1.0 if sum(x[i] * y[i] for i in range(3, 7)) < 0 else 1.0
        ch = [x[i] + (y[i] - x[i]) * t for i in range(10)]
        q = [x[i] + (y[i] * sign - x[i]) * t for i in range(3, 7)]
        n = math.sqrt(sum(c * c for c in q))
        ch[3:7] = [c / n for c in q]
        out.append(ch)
    return out


def bone_origins(m, channels):
    return {j['name']: tuple(w[1]) for j, w in zip(m.joints, skeleton(m, channels))}


def animation_deviation(src, src_zsk, cooked, cooked_zsk, samples=20):
    """Largest distance between the world position of a bone in the original and in the cooked
    animation, sampled at `samples` times per sequence (samples=0: at the time of every cooked
    frame instead); returns (fraction of height, where)."""
    lo, hi = bbox(src.array(0))
    a, b = sequences(src, src_zsk), sequences(cooked, cooked_zsk)
    worst, where = 0.0, ''
    for name in a:
        span = engine_duration(a[name])
        times = [span * i / (samples if a[name]['loop'] else samples - 1) for i in range(samples)]
        if not samples:
            times = [k / b[name]['fps'] for k in range(b[name]['num'])]
        for t in times:
            p, q = bone_origins(src, eval_anim(src, a[name], t)), bone_origins(cooked, eval_anim(cooked, b[name], t))
            for bone in q:
                d = math.sqrt(sum((p[bone][k] - q[bone][k]) ** 2 for k in range(3)))
                if d > worst:
                    worst, where = d, '%s t=%.3fs %s' % (name, t, bone)
    return worst / (hi[2] - lo[2]), where


def skinned(m, channels):
    """Small evaluator: vertex positions for one set of local joint channels (poses + frame data)."""
    if isinstance(channels, int):
        channels = decode_frame(m, channels)
    bind = [invert(x) for x in skeleton(m, [j['ch'] for j in m.joints])]
    mats = [compose(w, b) for w, b in zip(skeleton(m, channels), bind)]
    out = []
    for p, idx, wgt in zip(m.array(0), m.array(4), m.array(5)):
        acc = [0.0, 0.0, 0.0]
        for k in range(4):
            if wgt[k]:
                r, t = mats[idx[k]]
                for i in range(3):
                    acc[i] += wgt[k] / 255.0 * (r[i][0] * p[0] + r[i][1] * p[1] + r[i][2] * p[2] + t[i])
        out.append(tuple(acc))
    return out


def bbox(points):
    return [min(p[k] for p in points) for k in range(3)], [max(p[k] for p in points) for k in range(3)]


def bbox_change(a, b):
    """Largest move of a bbox face per axis, as a fraction of the original extent on that axis."""
    (alo, ahi), (blo, bhi) = bbox(a), bbox(b)
    return [max(abs(alo[k] - blo[k]), abs(ahi[k] - bhi[k])) / max(ahi[k] - alo[k], 1e-9) for k in range(3)]


def point_triangle_dist2(p, a, b, c):
    """Squared distance from p to triangle abc (Ericson, Real-Time Collision Detection 5.1.5)."""
    ab = (b[0] - a[0], b[1] - a[1], b[2] - a[2])
    ac = (c[0] - a[0], c[1] - a[1], c[2] - a[2])
    ap = (p[0] - a[0], p[1] - a[1], p[2] - a[2])
    d1 = ab[0] * ap[0] + ab[1] * ap[1] + ab[2] * ap[2]
    d2 = ac[0] * ap[0] + ac[1] * ap[1] + ac[2] * ap[2]
    if d1 <= 0 and d2 <= 0:
        q = a
    else:
        bp = (p[0] - b[0], p[1] - b[1], p[2] - b[2])
        d3 = ab[0] * bp[0] + ab[1] * bp[1] + ab[2] * bp[2]
        d4 = ac[0] * bp[0] + ac[1] * bp[1] + ac[2] * bp[2]
        cp = (p[0] - c[0], p[1] - c[1], p[2] - c[2])
        d5 = ab[0] * cp[0] + ab[1] * cp[1] + ab[2] * cp[2]
        d6 = ac[0] * cp[0] + ac[1] * cp[1] + ac[2] * cp[2]
        vc, vb, va = d1 * d4 - d3 * d2, d5 * d2 - d1 * d6, d3 * d6 - d5 * d4
        if d3 >= 0 and d4 <= d3:
            q = b
        elif d6 >= 0 and d5 <= d6:
            q = c
        elif vc <= 0 and d1 >= 0 and d3 <= 0:
            v = d1 / (d1 - d3)
            q = (a[0] + v * ab[0], a[1] + v * ab[1], a[2] + v * ab[2])
        elif vb <= 0 and d2 >= 0 and d6 <= 0:
            w = d2 / (d2 - d6)
            q = (a[0] + w * ac[0], a[1] + w * ac[1], a[2] + w * ac[2])
        elif va <= 0 and d4 - d3 >= 0 and d5 - d6 >= 0:
            w = (d4 - d3) / ((d4 - d3) + (d5 - d6))
            q = (b[0] + w * (c[0] - b[0]), b[1] + w * (c[1] - b[1]), b[2] + w * (c[2] - b[2]))
        else:
            denom = 1.0 / (va + vb + vc)
            v, w = vb * denom, vc * denom
            q = (a[0] + ab[0] * v + ac[0] * w, a[1] + ab[1] * v + ac[1] * w, a[2] + ab[2] * v + ac[2] * w)
    return (p[0] - q[0]) ** 2 + (p[1] - q[1]) ** 2 + (p[2] - q[2]) ** 2


def surface_deviation(orig, cooked):
    """(mean, max) distance from the original vertices to the cooked surface, per mesh,
    as a fraction of the model height."""
    op, cp = orig.array(0), cooked.array(0)
    dists = []
    for om, cm in zip(orig.meshes, cooked.meshes):
        tris = []
        for t in cooked.tris[cm['first_triangle']:cm['first_triangle'] + cm['num_triangles']]:
            a, b, c = cp[t[0]], cp[t[1]], cp[t[2]]
            tris.append((a, b, c, [min(a[k], b[k], c[k]) for k in range(3)], [max(a[k], b[k], c[k]) for k in range(3)]))
        for p in sorted(set(op[om['first_vertex']:om['first_vertex'] + om['num_vertices']])):
            best = float('inf')
            for a, b, c, lo, hi in tris:
                gap = sum(max(lo[k] - p[k], 0.0, p[k] - hi[k]) ** 2 for k in range(3))
                if gap < best:
                    best = min(best, point_triangle_dist2(p, a, b, c))
            dists.append(math.sqrt(best))
    lo, hi = bbox(op)
    height = hi[2] - lo[2]
    return sum(dists) / len(dists) / height, max(dists) / height


def zsk_lines(text, kind):
    out = []
    for line in text.splitlines():
        tok = iqm_check.tokenize_zsk_line(line)
        if tok and tok[0] == kind:
            out.append(tok)
    return out


def zsk_bones(text):
    """bone name -> sorted line kinds naming it (independent of the cooker's parser)."""
    where = {'attachment': 2, 'hitbox': 2, 'controller': 2, 'ragdoll': 1}
    out = {}
    for kind, at in where.items():
        for tok in zsk_lines(text, kind):
            out.setdefault(tok[at], set()).add(kind)
    return {k: sorted(v) for k, v in out.items()}


def winding_vote(m):
    pos, nrm = m.array(0), m.array(2)
    vote = 0
    for a, b, c in m.tris:
        e1 = [pos[b][k] - pos[a][k] for k in range(3)]
        e2 = [pos[c][k] - pos[a][k] for k in range(3)]
        g = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
        d = sum(g[k] * (nrm[a][k] + nrm[b][k] + nrm[c][k]) for k in range(3))
        vote += (d > 0) - (d < 0)
    return vote


def verify(tag, data, zsk, limits=None):
    """Structural checks every cooked file must pass; returns the parsed model."""
    path = save(tag, data, zsk)
    rep = iqm_check.validate_iqm_and_zsk(path, os.path.splitext(path)[0] + '.zsk')
    check(tag + ': iqm_check passes', rep['ok'], '; '.join(rep['errors'][:4]))
    m = zc.read_iqm(data)
    pos, bi, bw = m.array(0), m.array(4), m.array(5)
    check(tag + ': triangle indices in range', all(0 <= i < m.num_vertices for t in m.tris for i in t))
    check(tag + ': every array has one entry per vertex', all(len(a['data']) == m.num_vertices for a in m.arrays))
    ok = True
    for mesh in m.meshes:
        fv, nv, ft, nt = mesh['first_vertex'], mesh['num_vertices'], mesh['first_triangle'], mesh['num_triangles']
        ok &= nt > 0 and all(fv <= i < fv + nv for t in m.tris[ft:ft + nt] for i in t)
    check(tag + ': meshes non-empty, triangles inside their vertex range', ok)
    used = {i for t in m.tris for i in t}
    degenerate = 0
    for a, b, c in m.tris:
        e1 = [pos[b][k] - pos[a][k] for k in range(3)]
        e2 = [pos[c][k] - pos[a][k] for k in range(3)]
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
        if len({a, b, c}) < 3 or n[0] * n[0] + n[1] * n[1] + n[2] * n[2] < 1e-16:
            degenerate += 1
    check(tag + ': no degenerate triangles', degenerate == 0, '(%d)' % degenerate)
    dupes = 0
    for mesh in m.meshes:
        seen = set()
        for t in m.tris[mesh['first_triangle']:mesh['first_triangle'] + mesh['num_triangles']]:
            c = [pos[i] for i in t]
            k = c.index(min(c))
            key = tuple(c[k:] + c[:k])
            dupes += key in seen
            seen.add(key)
    check(tag + ': no duplicate triangle (same positions, same winding) within a mesh', dupes == 0, '(%d)' % dupes)
    seqs = sequences(m, zsk)
    check(tag + ': IQM anim fps equals the .zsk fps', all(f32(a['fps']) == seqs[a['name']]['fps'] for a in m.anims))
    engine_load(tag, path, m, zsk)
    check(tag + ': parents valid (-1 or < own index)', all(-1 <= j['parent'] < i for i, j in enumerate(m.joints))
          and all(p['parent'] == j['parent'] for p, j in zip(m.poses, m.joints)))
    check(tag + ': blend indices in range', all(i < len(m.joints) for v in bi for i in v))
    check(tag + ': weights sum to 255', all(sum(v) == 255 for v in bw))
    check(tag + ': frame data matches channel masks', all(len(f) == m.num_framechannels for f in m.frames)
          and (m.bounds is None or len(m.bounds) == len(m.frames)))
    names = {j['name'] for j in m.joints}
    missing = sorted(set(zsk_bones(zsk)) - names)
    check(tag + ': every .zsk bone exists', not missing, str(missing))
    anims = {a['name']: a for a in m.anims}
    check(tag + ': .zsk sequences and events in range',
          all(t[1] in anims for t in zsk_lines(zsk, 'sequence'))
          and all(t[1] in anims and 0 <= int(t[2]) < anims[t[1]]['num'] for t in zsk_lines(zsk, 'event')))
    if limits:
        check(tag + ': triangles <= %d' % limits['tris'], len(m.tris) <= limits['tris'], '(%d)' % len(m.tris))
        check(tag + ': bones <= %d' % limits['bones'], len(m.joints) <= limits['bones'], '(%d)' % len(m.joints))
        k = limits['weights']
        check(tag + ': at most %d weights per vertex' % k, all(sum(1 for w in v if w) <= k for v in bw))
        if k == 1:
            check(tag + ': exactly one weight of 255 per vertex', all(sorted(v) == [0, 0, 0, 255] for v in bw))
        check(tag + ': unreferenced vertices removed', len(used) == m.num_vertices or limits.get('keep_verts', False))
    return m


_harness = []


def engine_harness():
    """Path of a small program built from Quake/zero_skel.c, or None (no compiler)."""
    if not _harness:
        cc = shutil.which('gcc') or shutil.which('cc') or shutil.which('clang')
        quake = os.path.join(os.path.dirname(TOOLS), 'Quake')
        exe = None
        if not cc or not os.path.isfile(os.path.join(quake, 'zero_skel.c')):
            print('  NOTE: no C compiler on PATH - zskel_load_iqm / zskel_parse_zsk checks are SKIPPED')
        else:
            src, exe = os.path.join(TMP, 'harness.c'), os.path.join(TMP, 'harness.exe')
            with open(src, 'w') as f:
                f.write(HARNESS)
            r = subprocess.run([cc, '-O1', '-I', quake, src, os.path.join(quake, 'zero_skel.c'), '-lm', '-o', exe],
                               capture_output=True, text=True)
            if r.returncode != 0:
                print('  NOTE: the zero_skel.c harness did not compile - engine loader checks are SKIPPED: '
                      + (r.stderr.strip().splitlines() or ['?'])[-1])
                exe = None
        _harness.append(exe)
    return _harness[0]


engine_loads = 0


def engine_load(tag, path, m, zsk):
    """Every cooked pair must load through the engine library itself."""
    global engine_loads
    exe = engine_harness()
    if not exe:
        return
    r = subprocess.run([exe, path, path[:-4] + '.zsk'], capture_output=True, text=True)
    want = 'ok bones=%d sequences=%d frames=%d tris=%d events=%d hitboxes=%d attachments=%d' % (
        len(m.joints), len(m.anims), len(m.frames), len(m.tris), len(zsk_lines(zsk, 'event')),
        len(zsk_lines(zsk, 'hitbox')), len(zsk_lines(zsk, 'attachment')))
    engine_loads += 1
    check(tag + ': zskel_load_iqm + zskel_parse_zsk accept the pair', r.returncode == 0 and r.stdout.strip() == want,
          r.stdout.strip() + r.stderr.strip())


def cook(name, **kw):
    data, zsk = load(name)
    log = []
    out, zsk_out, info = zc.cook(data, zsk, log=log.append, **kw)
    return out, zsk_out, info, log


def run_cli(*args, seed='0'):
    env = dict(os.environ, PYTHONHASHSEED=seed)
    return subprocess.run([sys.executable, os.path.join(HERE, 'zcook_iqm.py')] + list(args),
                          capture_output=True, text=True, env=env)


# ---------------------------------------------------------------- tests

def test_round_trip():
    print('[round trip]')
    for name in MODELS:
        data, zsk = load(name)
        out, zsk_out, info, _log = cook(name)
        a, b = zc.read_iqm(data), zc.read_iqm(out)
        check(name + ': counts identical', zc.stats(a) == zc.stats(b) and len(a.meshes) == len(b.meshes))
        check(name + ': vertex arrays identical', [(x['type'], x['format'], x['size'], x['data']) for x in a.arrays]
              == [(x['type'], x['format'], x['size'], x['data']) for x in b.arrays])
        check(name + ': triangles, meshes, joints, poses, anims, frames, bounds identical',
              a.tris == b.tris and a.meshes == b.meshes and a.joints == b.joints and a.poses == b.poses
              and a.anims == b.anims and a.frames == b.frames and a.bounds == b.bounds)
        check(name + ': .zsk untouched', zsk_out == zsk)
        check(name + ': nothing applied', info['applied'] == [])
        print('  %s: rewritten file is %s' % (name, 'byte-identical' if out == data else 'not byte-identical (data equal)'))
        verify('roundtrip_' + name, out, zsk_out)
        # the exporter stores bounds of a vertex sample; the cooker skins every vertex, so its
        # boxes must contain the stored ones and agree with this file's own evaluator
        mine = zc.compute_bounds(a)
        worst = max(abs(x - y) for p, q in zip(mine, a.bounds) for x, y in zip(p, q))
        check(name + ': recomputed bounds contain the stored ones', all(
            p[k] <= q[k] + 1e-3 and p[3 + k] >= q[3 + k] - 1e-3 for p, q in zip(mine, a.bounds) for k in range(3))
            and all(p[6] >= q[6] - 1e-3 and p[7] >= q[7] - 1e-3 for p, q in zip(mine, a.bounds)))
        f = len(a.frames) // 3
        lo, hi = bbox(skinned(a, f))
        check(name + ': recomputed bounds equal the evaluator bbox', all(
            abs(mine[f][k] - lo[k]) < 1e-3 and abs(mine[f][3 + k] - hi[k]) < 1e-3 for k in range(3)))
        print('  %s: stored (exporter) bounds are up to %.2f units smaller than the full skinned bbox' % (name, worst))


def test_max_weights():
    print('[--max-weights]')
    for name in MODELS:
        data, _zsk = load(name)
        src = zc.read_iqm(data)
        for k in (1, 2):
            out, zsk_out, info, _log = cook(name, max_weights=k)
            m = verify('weights%d_%s' % (k, name), out, zsk_out, dict(tris=len(src.tris), bones=len(src.joints), weights=k))
            ok = True
            for v in range(src.num_vertices):
                want = sorted(((src.array(4)[v][s], src.array(5)[v][s]) for s in range(4) if src.array(5)[v][s]),
                              key=lambda p: (-p[1], p[0]))[:k]
                got = {m.array(4)[v][s] for s in range(4) if m.array(5)[v][s]}
                ok &= got <= {b for b, _w in want} and want[0][0] in got
            check('%s K=%d: the heaviest bones are the ones kept' % (name, k), ok)
            check('%s K=%d: geometry untouched' % (name, k), m.array(0) == src.array(0) and m.tris == src.tris)


def test_max_bones():
    print('[--max-bones]')
    data, zsk = load('soldier')
    src = zc.read_iqm(data)
    refs = zsk_bones(zsk)
    named = [j['name'] for j in src.joints if j['name'] in refs or j['parent'] < 0]
    closure = set(named)
    for j in src.joints:
        if j['name'] in closure:
            p = j['parent']
            while p >= 0:
                closure.add(src.joints[p]['name'])
                p = src.joints[p]['parent']
    structural = [j['name'] for j in src.joints if j['name'] in closure and j['name'] not in named]
    print('  soldier: %d bones named by the .zsk (or root): %s' % (len(named), ', '.join(
        '%s[%s]' % (n, '+'.join(refs.get(n, ['root']))) for n in named)))
    print('  soldier: +%d unnamed parents that cannot be removed (leaf-only rule): %s -> %d protected of %d'
          % (len(structural), ', '.join(structural), len(closure), len(src.joints)))
    hard, _soft = zc.protected_bones(src, zc.Zsk(zsk))
    check('soldier: cooker reports the same protected set', {src.joints[i]['name'] for i in hard} == closure)
    check('soldier: protected bones fit the rung 0 budget without dropping .zsk lines', len(closure) <= RUNG0['bones'],
          '(%d protected)' % len(closure))

    out, zsk_out, info, _log = cook('soldier', max_bones=20)
    m = verify('bones20_soldier', out, zsk_out, dict(tris=len(src.tris), bones=20, weights=4, keep_verts=True))
    check('soldier 20 bones: .zsk byte-identical, nothing dropped', zsk_out == zsk and not info['dropped_zsk'])
    check('soldier 20 bones: removed exactly the unprotected bones',
          sorted(info['removed_bones']) == sorted(j['name'] for j in src.joints if j['name'] not in closure))
    old = {j['name']: i for i, j in enumerate(src.joints)}
    same = len(m.frames) == len(src.frames)
    for f in range(0, len(src.frames), 7):
        a, b = decode_frame(src, f), decode_frame(m, f)
        same &= all(b[i] == a[old[j['name']]] for i, j in enumerate(m.joints))
    check('soldier 20 bones: kept bones keep their exact animation', same)
    check('soldier 20 bones: bind pose and parent names kept', all(
        j['ch'] == src.joints[old[j['name']]]['ch'] and (m.joints[j['parent']]['name'] if j['parent'] >= 0 else None)
        == (src.joints[src.joints[old[j['name']]]['parent']]['name'] if src.joints[old[j['name']]]['parent'] >= 0 else None)
        for j in m.joints))
    # weights of a removed bone arrive at its parent: thumb_l -> hand_l
    moved = True
    for v in range(src.num_vertices):
        for s in range(4):
            if src.array(5)[v][s] and src.joints[src.array(4)[v][s]]['name'] == 'thumb_l':
                moved &= any(m.array(5)[v][t] and m.joints[m.array(4)[v][t]]['name'] == 'hand_l' for t in range(4))
    check('soldier 20 bones: thumb_l weights went to hand_l', moved)

    # protected bones exceed the budget: clear failure, nothing written
    target = os.path.join(TMP, 'never.iqm')
    r = run_cli(MODELS['soldier'], target, '--max-bones', '19')
    check('soldier 19 bones: fails with exit code 2', r.returncode == 2, r.stderr)
    check('soldier 19 bones: message lists the protected bones', all(n in r.stderr for n in closure) and '--drop-zsk' in r.stderr)
    check('soldier 19 bones: no output written', not os.path.exists(target))
    try:
        zc.cook(data, zsk, max_bones=19, drop_zsk=['hitbox'])
        check('soldier 19 bones, drop hitbox only: still impossible', False)
    except zc.CookError:
        check('soldier 19 bones, drop hitbox only: still impossible', True)

    # --drop-zsk: only ragdoll lines of the removed bones go, hitboxes stay
    out, zsk_out, info, _log = cook('soldier', max_bones=18, drop_zsk=['ragdoll'])
    m = verify('bones18_soldier', out, zsk_out, dict(tris=len(src.tris), bones=18, weights=4, keep_verts=True))
    gone = set(info['removed_bones'])
    print('  soldier 18 bones + --drop-zsk ragdoll: removed %s; dropped: %s' % (', '.join(info['removed_bones']),
                                                                              ' | '.join(info['dropped_zsk'])))
    check('18 bones: hitbox, attachment, controller lines unchanged', all(
        zsk_lines(zsk_out, k) == zsk_lines(zsk, k) for k in ('hitbox', 'attachment', 'controller', 'sequence', 'event')))
    check('18 bones: dropped exactly the ragdoll lines of removed bones',
          zsk_lines(zsk_out, 'ragdoll') == [t for t in zsk_lines(zsk, 'ragdoll') if t[1] not in gone]
          and len(info['dropped_zsk']) == len(zsk_lines(zsk, 'ragdoll')) - len(zsk_lines(zsk_out, 'ragdoll')) == 2)

    out, zsk_out, info, _log = cook('robot', max_bones=20)
    check('robot 20 bones: already satisfied, skipped', info['applied'] == [] and out == load('robot')[0])
    out, zsk_out, info, _log = cook('robot', max_bones=12)
    verify('bones12_robot', out, zsk_out, dict(tris=264, bones=12, weights=4, keep_verts=True))


def test_max_tris():
    print('[--max-tris]')
    for name, budget in (('soldier', 500), ('robot', 200)):
        data, zsk = load(name)
        src = zc.read_iqm(data)
        t0 = time.time()
        out, zsk_out, info, _log = cook(name, max_tris=budget)
        elapsed = time.time() - t0
        m = verify('tris%d_%s' % (budget, name), out, zsk_out, dict(tris=budget, bones=len(src.joints), weights=4))
        check(name + ': .zsk untouched by decimation', zsk_out == zsk)
        original = set(zip(src.array(0), src.array(1), src.array(4), src.array(5)))
        check(name + ': every vertex inherits position/UV/weights of an original vertex',
              all(v in original for v in zip(m.array(0), m.array(1), m.array(4), m.array(5))))
        check(name + ': normals are unit length', all(abs(math.sqrt(sum(c * c for c in n)) - 1) < 1e-3 for n in m.array(2)))
        check(name + ': engine winding vote unchanged', (winding_vote(src) > 0) == (winding_vote(m) > 0)
              and abs(winding_vote(m)) == len(m.tris), '(%d of %d)' % (winding_vote(m), len(m.tris)))
        change = bbox_change(src.array(0), m.array(0))
        check(name + ': bind bbox changes < 5% per axis', max(change) < 0.05, str(change))
        mean, worst = surface_deviation(src, m)
        # the robot is a pile of small boxes (stress case: every collapse costs a corner)
        limit = 0.05 if name == 'soldier' else 0.10
        check(name + ': surface deviation sane (mean < 1%%, max < %d%% of height)' % (limit * 100), mean < 0.01 and worst < limit)
        print('  %s %d -> %d tris, %d -> %d verts in %.2fs; bbox change %s; surface deviation mean %.4f max %.4f of height'
              % (name, len(src.tris), len(m.tris), src.num_vertices, m.num_vertices, elapsed,
                 '/'.join('%.2f%%' % (100 * c) for c in change), mean, worst))
    check('budgets are proportional and never zero', zc.mesh_budgets([888, 96, 136], 500) == [396, 43, 61]
          and zc.mesh_budgets([1000, 1, 3], 10) == [8, 1, 1] and sum(zc.mesh_budgets([7, 9, 4], 5)) == 5)


def timing_checks(tag, src, src_zsk, m, zsk, step):
    """Durations, event times and animation fidelity of a frame-resampled model."""
    a, b = sequences(src, src_zsk), sequences(m, zsk)
    rows, ok_count, ok_time = [], True, True
    for name in a:
        n = a[name]['num']
        want = n if n < 2 else min(n, max(2, int(n / step + 0.5)))
        ok_count &= b[name]['num'] == want and b[name]['loop'] == a[name]['loop']
        da, db = engine_duration(a[name]), engine_duration(b[name])
        ok_time &= abs(da - db) <= 1e-6 * da
        rows.append((name, 'loop' if a[name]['loop'] else 'one-shot', n, b[name]['num'], a[name]['fps'], b[name]['fps'], da, db))
    check(tag + ': every sequence has max(2, round(N / S)) frames', ok_count)
    check(tag + ': loop period / one-shot duration unchanged under the engine formula (rel 1e-6)', ok_time,
          str([(r[0], r[6], r[7]) for r in rows]))
    events = True
    worst_event = 0.0
    for old, new in zip(zsk_lines(src_zsk, 'event'), zsk_lines(zsk, 'event')):
        name = old[1]
        t_old, t_new = int(old[2]) / a[name]['fps'], int(new[2]) / b[name]['fps']
        half = 0.5 / b[name]['fps']
        worst_event = max(worst_event, abs(t_old - t_new) * b[name]['fps'])
        events &= old[3:] == new[3:] and 0 <= int(new[2]) < b[name]['num'] and abs(t_old - t_new) <= half * (1 + 1e-6)
        # no other cooked frame would be closer
        events &= all(abs(k / b[name]['fps'] - t_old) >= abs(t_new - t_old) * (1 - 1e-6) for k in range(b[name]['num']))
    check(tag + ': every event fires within half a cooked frame of its original time, on the nearest frame', events)
    dev, where = animation_deviation(src, src_zsk, m, zsk)
    # a cooked frame shows exactly what the engine interpolates from the source at that time
    # (bones only: the rung may also have removed bones, never moved them)
    at_frames, at_where = animation_deviation(src, src_zsk, m, zsk, samples=0)
    check(tag + ': at every cooked frame time the bones are where the original animation has them (< 0.05% of height)',
          at_frames < 5e-4, '%.5f %s' % (at_frames, at_where))
    return rows, worst_event, dev, where


def test_frame_step():
    print('[--frame-step]')
    for name in MODELS:
        data, zsk = load(name)
        src = zc.read_iqm(data)
        out, zsk_out, info, log = cook(name, frame_step=2)
        m = verify('step2_' + name, out, zsk_out)
        rows, worst_event, dev, where = timing_checks(name + ' S=2', src, zsk, m, zsk_out, 2)
        for r in rows:
            print('  %s %-10s %-8s frames %2d -> %2d, fps %.7g -> %.7g, duration %.6f -> %.6f s' % ((name,) + r))
        print('  %s S=2: events at most %.2f cooked frames from the original time; bone positions deviate at most '
              '%.4f of model height (%s)' % (name, worst_event, dev, where))
        # between cooked frames the engine lerps over twice the time span: that is the information
        # the lower frame rate gives up (fast run cycle); 10% of height is the regression alarm
        check(name + ' S=2: bone world positions within 10% of model height at 20 times per sequence', dev < 0.10, '%.4f %s' % (dev, where))
        check(name + ': geometry, weights and bind pose untouched', m.array(0) == src.array(0) and m.joints == src.joints
              and m.array(5) == src.array(5) and m.tris == src.tris)
        # first frame of every sequence and last frame of every one-shot are the source poses
        a, b = sequences(src, zsk), sequences(m, zsk_out)
        ends = True
        for seq in a:
            pairs = [(a[seq]['first'], b[seq]['first'])]
            if not a[seq]['loop']:
                pairs.append((a[seq]['first'] + a[seq]['num'] - 1, b[seq]['first'] + b[seq]['num'] - 1))
            for fa, fb in pairs:
                x, y = decode_frame(src, fa), decode_frame(m, fb)
                ends &= all(abs(p - q) < 2e-4 for cx, cy in zip(x, y) for p, q in zip(cx, cy))
        check(name + ': first pose (and final pose of one-shots) preserved', ends)
        # finding 7: bounds are recomputed whenever frames change
        ok = len(m.bounds) == len(m.frames)
        for f in range(len(m.frames)):
            lo, hi = bbox(skinned(m, f))
            ok &= all(m.bounds[f][k] <= lo[k] + 1e-3 and m.bounds[f][3 + k] >= hi[k] - 1e-3 for k in range(3))
        check(name + ': bounds recomputed, every frame box contains its skinned vertices', ok)
        check(name + ': no warning for the stock events', not any('WARNING' in line for line in log))

    # ragdoll hand-off (ZR_HandoffTime) before / after, soldier deaths
    data, zsk = load('soldier')
    src = zc.read_iqm(data)
    out, zsk_out, _info, _log = cook('soldier', frame_step=2)
    m = zc.read_iqm(out)
    a, b = sequences(src, zsk), sequences(m, zsk_out)
    for old, new in zip(zsk_lines(zsk, 'event'), zsk_lines(zsk_out, 'event')):
        if old[3] == 'ragdoll':
            h0, h1 = engine_handoff(a[old[1]], int(old[2])), engine_handoff(b[new[1]], int(new[2]))
            print('  soldier %s: ragdoll hand-off %.4f -> %.4f s (its default term 0.27*num/fps cannot stay equal '
                  'together with (num-1)/fps)' % (old[1], h0, h1))
            check('soldier %s: hand-off moves by less than 0.03 s' % old[1], abs(h0 - h1) < 0.03)

    # findings 3/4: any step keeps the durations; a step beyond the sequence length clamps to 2 frames
    for step in (3, 5, 100):
        for name in MODELS:
            data, zsk = load(name)
            src = zc.read_iqm(data)
            out, zsk_out, _info, log = cook(name, frame_step=step)
            m = verify('step%d_%s' % (step, name), out, zsk_out)
            rows, worst_event, dev, where = timing_checks('%s S=%d' % (name, step), src, zsk, m, zsk_out, step)
            if step == 100:
                check('%s S=100: every sequence clamps to 2 frames' % name, all(r[3] == 2 for r in rows))
            print('  %s S=%d: %d -> %d frames, events <= %.2f cooked frames off, bone deviation %.4f of height'
                  % (name, step, len(src.frames), len(m.frames), worst_event, dev))
    out, zsk_out, info, _log = cook('soldier', frame_step=1)
    check('frame-step 1: nothing changes', out == load('soldier')[0] and info['applied'] == [])
    check('fps text survives the engine float cast', all(
        f32(float(zc.fps_text(f32(v)))) == f32(v) for v in (7.5, 15 * 4 / 9.0, 15 * 8 / 17.0, 1 / 3.0, 29.97, 1e-3, 120.0)))


def test_zsk_validation():
    print('[.zsk validation and events]')
    data, zsk = load('soldier')
    work = os.path.join(TMP, 'bad')
    os.makedirs(work)
    src_iqm = os.path.join(work, 'soldier.iqm')
    shutil.copy(MODELS['soldier'], src_iqm)

    def run(text, *args, raw=None):
        with open(src_iqm[:-4] + '.zsk', 'wb') as f:
            f.write(raw if raw is not None else text.encode('utf-8'))
        target = os.path.join(work, 'out.iqm')
        for stale in (target, target[:-4] + '.zsk'):
            if os.path.exists(stale):
                os.remove(stale)
        r = run_cli(src_iqm, target, *args)
        return r, os.path.exists(target) or os.path.exists(target[:-4] + '.zsk'), target

    cases = (('unknown bone in hitbox', zsk.replace('hitbox 1 head', 'hitbox 1 hed'), 'hed'),
             ('unknown bone in ragdoll', zsk.replace('ragdoll foot_l', 'ragdoll foot_x'), 'foot_x'),
             ('unknown bone in attachment', zsk.replace('attachment eyes head', 'attachment eyes nose'), 'nose'),
             ('unknown bone in controller', zsk.replace('controller 0 neck', 'controller 0 nek'), 'nek'),
             ('unknown sequence in sequence line', zsk.replace('sequence walk fps', 'sequence wlak fps'), 'wlak'),
             ('unknown sequence in event', zsk.replace('event run 3', 'event sprint 3'), 'sprint'),
             ('bad event frame', zsk.replace('event run 3', 'event run x3'), 'x3'))
    for label, text, word in cases:
        check(label + ': test input differs from the stock .zsk', text != zsk)
        for args in ((), ('--rung', '0')):
            r, written, _t = run(text, *args)
            check('%s %s: exit 2, named in the message, nothing written' % (label, ' '.join(args) or '(no op)'),
                  r.returncode == 2 and word in r.stderr and 'Traceback' not in r.stderr and not written, r.stderr[-200:])
    r, written, _t = run('', '--rung', '0', raw=zsk.encode('utf-8') + b'\n// \xff\xfe broken\n')
    check('non-UTF-8 .zsk: clean error, exit 2, nothing written', r.returncode == 2 and 'UTF-8' in r.stderr
          and 'Traceback' not in r.stderr and not written, r.stderr[-200:])

    # finding 1: events on the last frame / past the end always come out loadable
    edge = zsk.replace('event walk 12 footstep right', 'event walk 15 heel\nevent shoot 9 shell\nevent run 40 late')
    for args, tag in ((('--rung', '0'), 'rung0'), ((), 'noop'), (('--frame-step', '7'), 'step7')):
        r, written, target = run(edge, *args)
        check('edge events %s: cooks' % tag, r.returncode == 0 and written, r.stderr)
        if r.returncode:
            continue
        with open(target, 'rb') as f:
            out = f.read()
        with open(target[:-4] + '.zsk', encoding='utf-8', newline='') as f:
            zsk_out = f.read()
        m = verify('edge_' + tag, out, zsk_out)
        seqs = sequences(m, zsk_out)
        ev = {(t[1], t[3]): int(t[2]) for t in zsk_lines(zsk_out, 'event')}
        check('edge events %s: all inside their sequence' % tag, all(0 <= int(t[2]) < seqs[t[1]]['num']
                                                                    for t in zsk_lines(zsk_out, 'event')))
        check('edge events %s: out-of-range event clamped to the last frame with a warning' % tag,
              ev[('run', 'late')] == seqs['run']['num'] - 1 and 'WARNING' in r.stdout and 'late' in r.stdout)
        check('edge events %s: last-frame events stay on the last frame' % tag,
              ev[('walk', 'heel')] == seqs['walk']['num'] - 1 and ev[('shoot', 'shell')] == seqs['shoot']['num'] - 1)
    shutil.rmtree(work)


def test_rung0():
    print('[--rung 0]')
    for name in MODELS:
        data, zsk = load(name)
        src = zc.read_iqm(data)
        t0 = time.time()
        out, zsk_out, info, log = cook(name, rung=0)
        elapsed = time.time() - t0
        m = verify('rung0_' + name, out, zsk_out, dict(tris=RUNG0['tris'], bones=RUNG0['bones'], weights=1))
        check(name + ': no .zsk bone line dropped', not info['dropped_zsk'] and all(
            zsk_lines(zsk_out, k) == zsk_lines(zsk, k) for k in ('hitbox', 'ragdoll', 'attachment', 'controller', 'bodygroup')))
        b, a = info['before'], info['after']
        print('  %s: tris %d -> %d, verts %d -> %d, bones %d -> %d, weights %d -> %d, frames %d -> %d, bytes %d -> %d (%.2fs)'
              % (name, b['triangles'], a['triangles'], b['vertices'], a['vertices'], b['bones'], a['bones'],
                 b['max_weights'], a['max_weights'], b['frames'], a['frames'], b['file_size'], a['file_size'], elapsed))
        print('  %s: applied %s; removed bones: %s' % (name, ', '.join(info['applied']), ', '.join(info['removed_bones']) or '-'))
        change = bbox_change(src.array(0), m.array(0))
        check(name + ': bind bbox changes < 5% per axis', max(change) < 0.05, str(change))
        mean, worst = surface_deviation(src, m)
        print('  %s: bind bbox change %s; surface deviation mean %.4f, max %.4f of model height'
              % (name, '/'.join('%.2f%%' % (100 * c) for c in change), mean, worst))
        check(name + ': surface deviation sane (mean < 1%, max < 5% of height)', mean < 0.01 and worst < 0.05)
        worst_pose = 0.0
        sa, sb = sequences(src, zsk), sequences(m, zsk_out)
        names = [a['name'] for a in src.anims]
        for i in range(5):      # 5 sampled poses: same time in the original and the cooked animation
            seq = names[(i * len(names)) // 5]
            t = engine_duration(sa[seq]) * (i + 1) / 6.0
            change = bbox_change(skinned(src, eval_anim(src, sa[seq], t)), skinned(m, eval_anim(m, sb[seq], t)))
            worst_pose = max(worst_pose, max(change))
            check('%s: skinned bbox of %s at %.3fs within 8%% per axis' % (name, seq, t), max(change) < 0.08,
                  '/'.join('%.2f%%' % (100 * c) for c in change))
        print('  %s: skinned bbox over 5 sampled poses changes by at most %.2f%% per axis' % (name, 100 * worst_pose))
        rows, worst_event, dev, where = timing_checks(name + ' rung 0', src, zsk, m, zsk_out, RUNG0['frame_step'])
        check(name + ' rung 0: bone world positions within 10% of model height at 20 times per sequence', dev < 0.10,
              '%.4f %s' % (dev, where))
        print('  %s: bone positions deviate at most %.4f of model height (%s); events <= %.2f cooked frames off'
              % (name, dev, where, worst_event))
        # the stored per-frame bounds describe the cooked skin
        f = len(m.frames) // 2
        lo, hi = bbox(skinned(m, f))
        check(name + ': recomputed bounds contain the skinned vertices', all(
            m.bounds[f][k] <= lo[k] + 1e-3 and m.bounds[f][3 + k] >= hi[k] - 1e-3 for k in range(3)))

        # determinism: two separate processes with different hash seeds
        p1, p2 = os.path.join(TMP, 'det1_%s.iqm' % name), os.path.join(TMP, 'det2_%s.iqm' % name)
        r1 = run_cli(MODELS[name], p1, '--rung', '0', '--report', seed='1')
        r2 = run_cli(MODELS[name], p2, '--rung', '0', '--report', seed='4242')
        check(name + ': CLI succeeds', r1.returncode == 0 and r2.returncode == 0, r1.stderr + r2.stderr)
        same = open(p1, 'rb').read() == open(p2, 'rb').read() == out
        same &= open(p1[:-4] + '.zsk', newline='').read() == open(p2[:-4] + '.zsk', newline='').read() == zsk_out
        check(name + ': deterministic bytes across runs; CLI --rung 0 == cook(rung=0)', same)
        check(name + ': --report prints before/after counts', 'before' in r1.stdout and 'triangles' in r1.stdout
              and str(a['triangles']) in r1.stdout)
        again, _zsk_again, info2 = zc.cook(out, zsk_out, rung=0, frame_step=1)
        check(name + ': cooking a rung 0 file again changes nothing', again == out and info2['applied'] == [])


def test_other_rungs():
    print('[--rung 1..3]')
    data, zsk = load('soldier')
    for rung in (1, 2, 3):
        budget = zc.RUNGS[rung]
        out, zsk_out, info, _log = cook('soldier', rung=rung)
        verify('rung%d_soldier' % rung, out, zsk_out, dict(tris=budget['tris'], bones=budget['bones'],
                                                           weights=budget['weights'], keep_verts=True))
        a = info['after']
        print('  soldier rung %d: %d tris, %d bones, %d weights, %d frames (%s)' % (
            rung, a['triangles'], a['bones'], a['max_weights'], a['frames'], ', '.join(info['applied']) or 'unchanged'))
        if rung >= 2:
            check('rung %d: soldier already fits, file unchanged' % rung, out == data and zsk_out == zsk)
    r = run_cli(MODELS['soldier'], os.path.join(TMP, 'x.iqm'), '--max-weights', '5')
    check('bad --max-weights is rejected', r.returncode == 2)
    r = run_cli(MODELS['soldier'], os.path.join(TMP, 'x.iqm'), '--max-bones', '10', '--drop-zsk', 'bogus')
    check('bad --drop-zsk kind is rejected', r.returncode == 2 and 'bogus' in r.stderr)


def test_preview():
    print('[preview_iqm]')
    out, zsk_out, _info, _log = cook('soldier', rung=0)
    cooked = save('preview_src', out, zsk_out)
    for tag, path in (('orig', MODELS['soldier']), ('rung0', cooked)):
        png = os.path.join(TMP, 'preview_%s.png' % tag)
        code = preview_iqm.main([path, png, '--size', '160x200'])
        with open(png, 'rb') as f:
            raw = f.read()
        w, h = struct.unpack('>II', raw[16:24])
        check('preview %s: valid PNG of 320x200' % tag, code == 0 and raw[:8] == b'\x89PNG\r\n\x1a\n' and (w, h) == (320, 200))
        size = struct.unpack('>I', raw[33:37])[0]
        pixels = zlib.decompress(raw[41:41 + size])
        rows = [pixels[y * (1 + w * 3) + 1:(y + 1) * (1 + w * 3)] for y in range(h)]
        bg = bytes(preview_iqm.BACKGROUND)
        covered = [sum(1 for y in range(h) for x in range(half * 160, half * 160 + 160) if rows[y][x * 3:x * 3 + 3] != bg)
                   for half in (0, 1)]
        check('preview %s: both views show the model' % tag, len(pixels) == h * (1 + w * 3) and min(covered) > 600, str(covered))


HARNESS = r'''
#include "zero_skel.h"
#include <stdio.h>
#include <stdlib.h>
static char *slurp(const char *p, long *n) { FILE *f = fopen(p, "rb"); char *b; if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = ftell(f); fseek(f, 0, SEEK_SET); b = (char *)malloc(*n + 1);
    if (fread(b, 1, *n, f) != (size_t)*n) return NULL; b[*n] = 0; fclose(f); return b; }
int main(int argc, char **argv) {
    static zskel_model_t m; long n, zn; char *iqm = slurp(argv[1], &n), *zsk = slurp(argv[2], &zn); int r;
    if (argc < 3 || !iqm || !zsk) return 3;
    r = zskel_load_iqm(iqm, (size_t)n, &m, NULL);
    if (r != ZSKEL_OK) { printf("load %d\n", r); return 1; }
    r = zskel_parse_zsk(zsk, &m);
    if (r != ZSKEL_OK) { printf("zsk %d\n", r); return 1; }
    printf("ok bones=%d sequences=%d frames=%u tris=%u events=%d hitboxes=%d attachments=%d\n", m.num_bones,
           m.num_sequences, (unsigned)m.num_frames, (unsigned)m.num_triangles, m.num_events, m.num_hitboxes, m.num_attachments);
    return 0; }
'''


def test_engine_loader():
    print('[engine loader: Quake/zero_skel.c]')
    if engine_harness():
        print('  %d cooked .iqm/.zsk pairs were loaded through zskel_load_iqm + zskel_parse_zsk' % engine_loads)
        check('engine loader ran on every verified pair', engine_loads >= 25)


def main():
    t0 = time.time()
    try:
        for test in (test_round_trip, test_max_weights, test_max_bones, test_max_tris, test_frame_step, test_zsk_validation, test_rung0,
                     test_other_rungs, test_preview, test_engine_loader):
            test()
    finally:
        shutil.rmtree(TMP, ignore_errors=True)
    print('%d checks passed, %d failed (%.1fs)' % (passed, failed, time.time() - t0))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())

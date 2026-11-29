#!/usr/bin/env python3
"""Zero Engine model cooker: IQM v2 (+ .zsk side file) -> power-scale rung variant.

Python 3 standard library only (runs on a plain Windows Python, no NumPy).

Operations, always applied in this order (each one optional):
  1. --max-weights K   keep the K heaviest bone weights per vertex (ubyte, sum 255)
  2. --max-bones N     remove the cheapest removable leaf bones, weights go to the parent
  3. --max-tris T      quadric-error edge collapse (endpoint placement, per-mesh budgets)
  4. --frame-step S    resample each sequence to max(2, round(N / S)) frames, same duration
  5. bounds            per-frame bbox/radius recomputed when anything above changed
  --rung R applies the budget table below; operations that are already satisfied are skipped.

Protected bones (--max-bones): every root bone and every bone a .zsk line names
(attachment, hitbox, controller, ragdoll). Only leaves are removed, so the ancestors of a
protected bone stay as well. If that set alone is larger than N the cooker stops and lists
it, unless --drop-zsk KIND[,KIND...] allows the named line kinds to be dropped together with
their bone (kinds listed first are sacrificed first; unreferenced bones always go first).

Usage:
  python zcook_iqm.py IN.iqm OUT.iqm --rung 0 --report
  python zcook_iqm.py IN.iqm OUT.iqm --max-tris 500 --max-bones 20 --max-weights 1 --frame-step 2

GPL-2.0-or-later, Zero Engine project, 2026.
"""
from __future__ import annotations

import argparse
import heapq
import math
import os
import struct
import sys

# power scale budgets per character model (Quake/zero_quality.c, ztiers)
RUNGS = {
    0: {'tris': 500, 'bones': 20, 'weights': 1, 'frame_step': 2},     # PS1 / Saturn class
    1: {'tris': 800, 'bones': 24, 'weights': 2, 'frame_step': 1},     # N64
    2: {'tris': 4000, 'bones': 64, 'weights': 4, 'frame_step': 1},    # PS2 class
    3: {'tris': 15000, 'bones': 128, 'weights': 4, 'frame_step': 1},
}

IQM_MAGIC = b'INTERQUAKEMODEL\x00'
IQM_POSITION, IQM_TEXCOORD, IQM_NORMAL, IQM_TANGENT, IQM_BLENDINDEXES, IQM_BLENDWEIGHTS = range(6)
IQM_UBYTE, IQM_FLOAT = 1, 7
FORMAT_CODES = {0: 'b', 1: 'B', 2: 'h', 3: 'H', 4: 'i', 5: 'I', 6: 'e', 7: 'f', 8: 'd'}
ZSK_BONE_TOKEN = {'attachment': 2, 'hitbox': 2, 'controller': 2, 'ragdoll': 1}
ZSK_DROPPABLE = tuple(ZSK_BONE_TOKEN)

# decimation tuning (dimensionless; penalties are multiples of edge_length^2 * area)
NORMAL_GROUP_COS = 0.9      # corners whose original normals agree this well shade together
FLIP_COS = 0.2              # a collapse may not turn a face normal further than this
BORDER_WEIGHT = 4.0         # constraint plane weight on open borders
SEAM_WEIGHT = 1.0           # constraint plane weight on UV seams
SKIN_PENALTY = 0.1          # moving a vertex onto one skinned to other bones
SEAM_PENALTY = 1.0          # a UV wedge loses its chart (texture stretches over the seam)
BORDER_PENALTY = 4.0        # a border vertex is pulled into the interior
FLIP_PENALTY = 16.0         # only in the relaxed pass
POSE_SAMPLES = 12           # animation frames that take part in the error metric


class CookError(Exception):
    """The request cannot be fulfilled (budget, protected bones, unsupported file)."""


# ------------------------------------------------------------------------------ IQM file

class Model:
    """An IQM v2 file in plain Python lists; ints and float32 values round-trip exactly."""

    def __init__(self):
        self.flags = 0
        self.meshes = []        # dict name, material, first_vertex, num_vertices, first_triangle, num_triangles
        self.arrays = []        # dict type, flags, format, size, data (one tuple per vertex)
        self.num_vertices = 0
        self.tris = []          # (a, b, c)
        self.adjacency = False  # the file carried an adjacency table (rebuilt on write)
        self.joints = []        # dict name, parent, ch (10 floats: t3 q4 s3)
        self.poses = []         # dict parent, mask, offsets (10), scales (10)
        self.anims = []         # dict name, first, num, fps, flags
        self.frames = []        # per frame: list of ushort channel values
        self.bounds = None      # per frame: 8 floats (bbmin, bbmax, xyradius, radius)
        self.comment = b''

    def array(self, kind):
        for a in self.arrays:
            if a['type'] == kind:
                return a['data']
        return None

    @property
    def num_framechannels(self):
        return sum(bin(p['mask']).count('1') for p in self.poses)


def read_iqm(data):
    if len(data) < 124 or data[:16] != IQM_MAGIC:
        raise CookError('not an IQM file (bad magic or truncated header)')
    h = struct.unpack_from('<27I', data, 16)
    if h[0] != 2:
        raise CookError('IQM version %u, expected 2' % h[0])
    size = min(h[1], len(data))
    (num_text, ofs_text, num_meshes, ofs_meshes, num_va, num_verts, ofs_va, num_tris, ofs_tris, ofs_adj,
     num_joints, ofs_joints, num_poses, ofs_poses, num_anims, ofs_anims, num_frames, num_fc, ofs_frames,
     ofs_bounds, num_comment, ofs_comment, num_ext, _ofs_ext) = h[3:27]

    def span(ofs, count, stride, what):
        if count and (ofs < 124 or ofs + count * stride > size):
            raise CookError('IQM %s out of range' % what)

    span(ofs_text, num_text, 1, 'text')
    text = data[ofs_text:ofs_text + num_text]

    def string(ofs):
        if ofs >= len(text):
            raise CookError('IQM string offset out of range')
        end = text.find(b'\x00', ofs)
        return text[ofs:end if end >= 0 else len(text)].decode('utf-8', errors='replace')

    m = Model()
    m.flags = h[2]
    span(ofs_meshes, num_meshes, 24, 'meshes')
    for i in range(num_meshes):
        n, mat, fv, nv, ft, nt = struct.unpack_from('<6I', data, ofs_meshes + i * 24)
        m.meshes.append({'name': string(n), 'material': string(mat), 'first_vertex': fv, 'num_vertices': nv,
                         'first_triangle': ft, 'num_triangles': nt})
    m.num_vertices = num_verts
    span(ofs_va, num_va, 20, 'vertex arrays')
    for i in range(num_va):
        kind, flags, fmt, comps, ofs = struct.unpack_from('<5I', data, ofs_va + i * 20)
        if fmt not in FORMAT_CODES or not comps:
            raise CookError('vertex array %d has an unsupported format' % i)
        code = FORMAT_CODES[fmt]
        span(ofs, num_verts * comps, struct.calcsize(code), 'vertex array data')
        flat = struct.unpack_from('<%d%s' % (num_verts * comps, code), data, ofs)
        m.arrays.append({'type': kind, 'flags': flags, 'format': fmt, 'size': comps,
                         'data': [flat[v * comps:(v + 1) * comps] for v in range(num_verts)]})
    for kind, fmt, comps, name in ((IQM_POSITION, IQM_FLOAT, 3, 'position'), (IQM_TEXCOORD, IQM_FLOAT, 2, 'texcoord'),
                                   (IQM_NORMAL, IQM_FLOAT, 3, 'normal'), (IQM_BLENDINDEXES, IQM_UBYTE, 4, 'blendindexes'),
                                   (IQM_BLENDWEIGHTS, IQM_UBYTE, 4, 'blendweights')):
        for a in m.arrays:
            if a['type'] == kind and (a['format'] != fmt or a['size'] != comps):
                raise CookError('%s array is not in the format the engine loads' % name)
    if num_verts and m.array(IQM_POSITION) is None:
        raise CookError('IQM has no float3 positions')
    span(ofs_tris, num_tris, 12, 'triangles')
    flat = struct.unpack_from('<%dI' % (num_tris * 3), data, ofs_tris)
    m.tris = [flat[i * 3:i * 3 + 3] for i in range(num_tris)]
    if any(i >= num_verts for i in flat):
        raise CookError('a triangle references a missing vertex')
    m.adjacency = ofs_adj != 0
    span(ofs_joints, num_joints, 48, 'joints')
    for i in range(num_joints):
        n, parent = struct.unpack_from('<Ii', data, ofs_joints + i * 48)
        if parent >= i:
            raise CookError('joint %d has parent %d (parents must come first)' % (i, parent))
        m.joints.append({'name': string(n), 'parent': parent,
                         'ch': list(struct.unpack_from('<10f', data, ofs_joints + i * 48 + 8))})
    if num_poses and num_poses != num_joints:
        raise CookError('%u poses for %u joints' % (num_poses, num_joints))
    span(ofs_poses, num_poses, 88, 'poses')
    for i in range(num_poses):
        parent, mask = struct.unpack_from('<iI', data, ofs_poses + i * 88)
        v = struct.unpack_from('<20f', data, ofs_poses + i * 88 + 8)
        m.poses.append({'parent': parent, 'mask': mask & 0x3ff, 'offsets': list(v[:10]), 'scales': list(v[10:])})
    if m.num_framechannels != num_fc:
        raise CookError('pose channel masks (%d) do not match num_framechannels (%d)' % (m.num_framechannels, num_fc))
    span(ofs_anims, num_anims, 20, 'anims')
    for i in range(num_anims):
        n, first, num, fps, flags = struct.unpack_from('<3IfI', data, ofs_anims + i * 20)
        if not num or first + num > num_frames:
            raise CookError('animation %s out of range' % string(n))
        m.anims.append({'name': string(n), 'first': first, 'num': num, 'fps': fps, 'flags': flags})
    span(ofs_frames, num_frames * num_fc, 2, 'frames')
    flat = struct.unpack_from('<%dH' % (num_frames * num_fc), data, ofs_frames) if num_frames * num_fc else ()
    m.frames = [list(flat[f * num_fc:(f + 1) * num_fc]) for f in range(num_frames)]
    if ofs_bounds:
        span(ofs_bounds, num_frames, 32, 'bounds')
        m.bounds = [struct.unpack_from('<8f', data, ofs_bounds + f * 32) for f in range(num_frames)]
    if num_comment:
        span(ofs_comment, num_comment, 1, 'comment')
        m.comment = data[ofs_comment:ofs_comment + num_comment]
    m.dropped_extensions = num_ext
    return m


def _adjacency(tris):
    edge = {}
    for t, (a, b, c) in enumerate(tris):
        edge[(a, b)] = t
        edge[(b, c)] = t
        edge[(c, a)] = t
    none = 0xFFFFFFFF
    return [(edge.get((b, a), none), edge.get((c, b), none), edge.get((a, c), none)) for a, b, c in tris]


def write_iqm(m):
    """Serialise in the exporter's chunk order (text, meshes, array data, array table, triangles,
    adjacency, joints, poses, anims, frames, bounds, comment); every chunk 4-byte aligned."""
    text = bytearray(b'\x00')
    known = {'': 0}

    def string(s):
        if s not in known:
            known[s] = len(text)
            text.extend(s.encode('utf-8') + b'\x00')
        return known[s]

    mesh_rec = [(string(x['name']), string(x['material'])) for x in m.meshes]
    joint_rec = [string(j['name']) for j in m.joints]
    anim_rec = [string(a['name']) for a in m.anims]
    buf = bytearray(124)

    def chunk(raw):
        if not raw:
            return 0
        buf.extend(b'\x00' * (-len(buf) & 3))
        ofs = len(buf)
        buf.extend(raw)
        return ofs

    ofs_text = chunk(bytes(text))
    ofs_meshes = chunk(b''.join(struct.pack('<6I', n, mat, x['first_vertex'], x['num_vertices'], x['first_triangle'],
                                            x['num_triangles']) for (n, mat), x in zip(mesh_rec, m.meshes)))
    table = bytearray()
    for a in m.arrays:
        flat = [c for v in a['data'] for c in v]
        ofs = chunk(struct.pack('<%d%s' % (len(flat), FORMAT_CODES[a['format']]), *flat))
        table.extend(struct.pack('<5I', a['type'], a['flags'], a['format'], a['size'], ofs))
    ofs_va = chunk(bytes(table))
    ofs_tris = chunk(b''.join(struct.pack('<3I', *t) for t in m.tris))
    ofs_adj = chunk(b''.join(struct.pack('<3I', *t) for t in _adjacency(m.tris))) if m.adjacency else 0
    ofs_joints = chunk(b''.join(struct.pack('<Ii10f', n, j['parent'], *j['ch']) for n, j in zip(joint_rec, m.joints)))
    ofs_poses = chunk(b''.join(struct.pack('<iI20f', p['parent'], p['mask'], *(p['offsets'] + p['scales']))
                               for p in m.poses))
    ofs_anims = chunk(b''.join(struct.pack('<3IfI', n, a['first'], a['num'], a['fps'], a['flags'])
                               for n, a in zip(anim_rec, m.anims)))
    num_fc = m.num_framechannels
    ofs_frames = chunk(b''.join(struct.pack('<%dH' % num_fc, *f) for f in m.frames)) if num_fc else 0
    ofs_bounds = chunk(b''.join(struct.pack('<8f', *b) for b in m.bounds)) if m.bounds else 0
    ofs_comment = chunk(m.comment)
    buf.extend(b'\x00' * (-len(buf) & 3))
    header = (2, len(buf), m.flags, len(text), ofs_text, len(m.meshes), ofs_meshes, len(m.arrays), m.num_vertices,
              ofs_va, len(m.tris), ofs_tris, ofs_adj, len(m.joints), ofs_joints, len(m.poses), ofs_poses,
              len(m.anims), ofs_anims, len(m.frames), num_fc, ofs_frames, ofs_bounds, len(m.comment), ofs_comment, 0, 0)
    buf[:124] = struct.pack('<16s27I', IQM_MAGIC, *header)
    return bytes(buf)


# ------------------------------------------------------------------------------ .zsk side file

def zsk_tokens(line):
    """Tokens of one .zsk line as (text, start, end); same rules as ZS_TokenizeLine / zero_skel.c.
    Returns None for a line the engine would reject (unterminated quote)."""
    out, i, n = [], 0, len(line)
    while i < n:
        while i < n and line[i].isspace():
            i += 1
        if i >= n or line.startswith('//', i):
            break
        start = i
        if line[i] == '"':
            i += 1
            chars = []
            while i < n and line[i] != '"':
                if line[i] == '\\' and i + 1 < n and line[i + 1] in '"\\':
                    i += 1
                chars.append(line[i])
                i += 1
            if i >= n:
                return None
            i += 1
            out.append((''.join(chars), start, i))
        else:
            while i < n and not line[i].isspace() and not line.startswith('//', i):
                i += 1
            out.append((line[start:i], start, i))
    return out


class Zsk:
    """Line-preserving view of a .zsk: untouched lines are written back byte for byte."""

    def __init__(self, text):
        self.newline = '\r\n' if '\r\n' in text else '\n'
        self.lines = [ln[:-1] if ln.endswith('\r') else ln for ln in text.split('\n')]

    def text(self):
        return self.newline.join(self.lines)

    def entries(self):
        for i, line in enumerate(self.lines):
            tok = zsk_tokens(line)
            if tok:
                yield i, tok

    def bone_refs(self):
        """bone name -> {line kind: [line index, ...]}"""
        refs = {}
        for i, tok in self.entries():
            at = ZSK_BONE_TOKEN.get(tok[0][0])
            if at is not None and len(tok) > at:
                refs.setdefault(tok[at][0], {}).setdefault(tok[0][0], []).append(i)
        return refs

    def replace_token(self, index, tok, value):
        _text, start, end = tok
        self.lines[index] = self.lines[index][:start] + value + self.lines[index][end:]

    def drop_lines(self, indexes):
        gone = set(indexes)
        self.lines = [ln for i, ln in enumerate(self.lines) if i not in gone]


# ------------------------------------------------------------------------------ small math

def _sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _trs_matrix(ch):
    """Row-major 3x4 from an IQM channel set (t3, q xyzw, s3), like ZS_Matrix."""
    x, y, z, w = ch[3:7]
    n = math.sqrt(x * x + y * y + z * z + w * w) or 1.0
    x, y, z, w = x / n, y / n, z / n, w / n
    sx, sy, sz = ch[7:10]
    return ((1 - 2 * (y * y + z * z)) * sx, 2 * (x * y - z * w) * sy, 2 * (x * z + y * w) * sz, ch[0],
            2 * (x * y + z * w) * sx, (1 - 2 * (x * x + z * z)) * sy, 2 * (y * z - x * w) * sz, ch[1],
            2 * (x * z - y * w) * sx, 2 * (y * z + x * w) * sy, (1 - 2 * (x * x + y * y)) * sz, ch[2])


def _mat_mul(a, b):
    return (a[0] * b[0] + a[1] * b[4] + a[2] * b[8], a[0] * b[1] + a[1] * b[5] + a[2] * b[9],
            a[0] * b[2] + a[1] * b[6] + a[2] * b[10], a[0] * b[3] + a[1] * b[7] + a[2] * b[11] + a[3],
            a[4] * b[0] + a[5] * b[4] + a[6] * b[8], a[4] * b[1] + a[5] * b[5] + a[6] * b[9],
            a[4] * b[2] + a[5] * b[6] + a[6] * b[10], a[4] * b[3] + a[5] * b[7] + a[6] * b[11] + a[7],
            a[8] * b[0] + a[9] * b[4] + a[10] * b[8], a[8] * b[1] + a[9] * b[5] + a[10] * b[9],
            a[8] * b[2] + a[9] * b[6] + a[10] * b[10], a[8] * b[3] + a[9] * b[7] + a[10] * b[11] + a[11])


def _mat_invert(m):
    a, b, c, d, e, f, g, h, i = m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    if abs(det) < 1e-20:
        raise CookError('a joint has a degenerate bind pose')
    r = ((e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
         (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
         (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det)
    t = (m[3], m[7], m[11])
    return (r[0], r[1], r[2], -(r[0] * t[0] + r[1] * t[1] + r[2] * t[2]),
            r[3], r[4], r[5], -(r[3] * t[0] + r[4] * t[1] + r[5] * t[2]),
            r[6], r[7], r[8], -(r[6] * t[0] + r[7] * t[1] + r[8] * t[2]))


def frame_channels(m, frame):
    """Decoded local channel sets (10 floats per joint) of one frame."""
    out, data, used = [], m.frames[frame], 0
    for p in m.poses:
        ch = list(p['offsets'])
        for c in range(10):
            if p['mask'] >> c & 1:
                ch[c] += data[used] * p['scales'][c]
                used += 1
        out.append(ch)
    return out


def world_matrices(m, channels):
    out = []
    for j, ch in zip(m.joints, channels):
        local = _trs_matrix(ch)
        out.append(_mat_mul(out[j['parent']], local) if j['parent'] >= 0 else local)
    return out


def compute_bounds(m):
    """Per-frame bbox, xy radius and radius of the skinned vertices plus joint origins."""
    pos, bi, bw = m.array(IQM_POSITION), m.array(IQM_BLENDINDEXES), m.array(IQM_BLENDWEIGHTS)
    if not m.frames or not m.joints or pos is None:
        return m.bounds
    if bi is None or bw is None:
        bi, bw = [(0, 0, 0, 0)] * len(pos), [(255, 0, 0, 0)] * len(pos)
    unique = sorted(set(zip(pos, bi, bw)))      # flat shaded models repeat most vertices
    invbind = [_mat_invert(x) for x in world_matrices(m, [j['ch'] for j in m.joints])]
    bounds = []
    for f in range(len(m.frames)):
        world = world_matrices(m, frame_channels(m, f))
        skin = [_mat_mul(w, ib) for w, ib in zip(world, invbind)]
        pts = [(w[3], w[7], w[11]) for w in world]
        for (x, y, z), idx, wgt in unique:
            sx = sy = sz = 0.0
            for k in range(4):
                if wgt[k]:
                    s, w = skin[idx[k]], wgt[k] / 255.0
                    sx += w * (s[0] * x + s[1] * y + s[2] * z + s[3])
                    sy += w * (s[4] * x + s[5] * y + s[6] * z + s[7])
                    sz += w * (s[8] * x + s[9] * y + s[10] * z + s[11])
            pts.append((sx, sy, sz))
        bounds.append((min(p[0] for p in pts), min(p[1] for p in pts), min(p[2] for p in pts),
                       max(p[0] for p in pts), max(p[1] for p in pts), max(p[2] for p in pts),
                       max(math.hypot(p[0], p[1]) for p in pts),
                       max(math.sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]) for p in pts)))
    return bounds


# ------------------------------------------------------------------------------ 1. weights

def _normalise_weights(pairs):
    """[(bone, weight)] -> ubyte weights summing to 255 (largest remainder), heaviest first."""
    pairs = sorted(pairs, key=lambda p: (-p[1], p[0]))
    total = sum(w for _b, w in pairs)
    if not total:
        return [(pairs[0][0] if pairs else 0, 255)]
    exact = [w * 255.0 / total for _b, w in pairs]
    ints = [int(x) for x in exact]
    order = sorted(range(len(pairs)), key=lambda i: (-(exact[i] - ints[i]), i))
    for i in order[:255 - sum(ints)]:
        ints[i] += 1
    return [(b, w) for (b, _), w in zip(pairs, ints) if w]


def _store_weights(m, v, pairs):
    pairs = pairs + [(0, 0)] * (4 - len(pairs))
    m.array(IQM_BLENDINDEXES)[v] = tuple(b for b, _w in pairs)
    m.array(IQM_BLENDWEIGHTS)[v] = tuple(w for _b, w in pairs)


def max_weights_per_vertex(m):
    bw = m.array(IQM_BLENDWEIGHTS)
    return max((sum(1 for w in v if w) for v in bw), default=0) if bw else 0


def limit_weights(m, k, log):
    bi, bw = m.array(IQM_BLENDINDEXES), m.array(IQM_BLENDWEIGHTS)
    if bi is None or bw is None:
        log('max-weights: the model has no blend arrays, nothing to do')
        return 0
    changed = 0
    for v in range(m.num_vertices):
        pairs = sorted(((bi[v][s], bw[v][s]) for s in range(4) if bw[v][s]), key=lambda p: (-p[1], p[0]))
        if len(pairs) > k:
            _store_weights(m, v, _normalise_weights(pairs[:k]))
            changed += 1
    log('max-weights %d: %d of %d vertices reduced' % (k, changed, m.num_vertices))
    return changed


# ------------------------------------------------------------------------------ 2. bones

def protected_bones(m, zsk, drop_kinds=()):
    """(hard, soft): hard = bone index -> reasons (never removed, includes the ancestors of a
    hard bone); soft = bone index -> kinds, referenced only by line kinds --drop-zsk allows."""
    refs = zsk.bone_refs() if zsk else {}
    hard, soft = {}, {}
    for i, j in enumerate(m.joints):
        kinds = sorted(refs.get(j['name'], {}))
        keep = [k for k in kinds if k not in drop_kinds]
        if j['parent'] < 0:
            keep.insert(0, 'root')
        if keep:
            hard[i] = keep
        elif kinds:
            soft[i] = kinds
    for i in sorted(hard, reverse=True):
        p = m.joints[i]['parent']
        while p >= 0 and p not in hard:
            hard[p] = ['parent of ' + m.joints[i]['name']]
            soft.pop(p, None)
            p = m.joints[p]['parent']
    return hard, soft


def reduce_bones(m, zsk, max_bones, drop_kinds, log):
    """Returns the removed bone names and the dropped .zsk lines."""
    n = len(m.joints)
    if n <= max_bones:
        return [], []
    if max_bones < 1:
        raise CookError('--max-bones must be at least 1')
    hard, soft = protected_bones(m, zsk, drop_kinds)
    if len(hard) > max_bones:
        names = ', '.join('%s (%s)' % (m.joints[i]['name'], '+'.join(hard[i])) for i in sorted(hard))
        raise CookError('cannot reach %d bones: %d bones are protected by the .zsk or the hierarchy: %s. '
                        'Allow line kinds to be dropped with --drop-zsk (kinds: %s) or raise --max-bones.'
                        % (max_bones, len(hard), names, ','.join(ZSK_DROPPABLE)))
    bi, bw = m.array(IQM_BLENDINDEXES), m.array(IQM_BLENDWEIGHTS)
    influence = [0] * n
    if bi is not None and bw is not None:
        for idx, wgt in zip(bi, bw):
            for s in range(4):
                if wgt[s]:
                    influence[idx[s]] += wgt[s]
    alive = [True] * n
    target = list(range(n))             # bone -> surviving bone its weights go to
    removed = []
    rank = {k: r for r, k in enumerate(drop_kinds)}
    count = n
    while count > max_bones:
        parents = {m.joints[i]['parent'] for i in range(n) if alive[i]}
        leaves = [i for i in range(n) if alive[i] and i not in parents and i not in hard]
        free = [i for i in leaves if i not in soft]
        if free:
            pick = min(free, key=lambda i: (influence[i], -i))
        else:   # only bones the .zsk names are left: sacrifice the kinds listed first
            pick = min(leaves, key=lambda i: (min(rank[k] for k in soft[i]), influence[i], -i))
        parent = m.joints[pick]['parent']
        alive[pick] = False
        influence[parent] += influence[pick]
        target[pick] = parent
        removed.append(pick)
        count -= 1
    for i in range(n):                  # parents come first, so one pass resolves chains
        if not alive[i]:
            target[i] = target[target[i]]
    new_index, kept = {}, []
    for i in range(n):
        if alive[i]:
            new_index[i] = len(kept)
            kept.append(i)
    remap = [new_index[target[i]] for i in range(n)]

    if bi is not None and bw is not None:
        for v in range(m.num_vertices):
            merged = {}
            for s in range(4):
                if bw[v][s]:
                    b = remap[bi[v][s]]
                    merged[b] = merged.get(b, 0) + bw[v][s]
            if not merged:
                merged = {remap[bi[v][0]]: 255}
            pairs = sorted(merged.items(), key=lambda p: (-p[1], p[0]))
            _store_weights(m, v, pairs if sum(merged.values()) == 255 else _normalise_weights(pairs))

    # frame channels of removed bones are cut out; the others keep their packed values
    if m.poses:
        keep_cols, col = [], 0
        for i, p in enumerate(m.poses):
            width = bin(p['mask']).count('1')
            if alive[i]:
                keep_cols.extend(range(col, col + width))
            col += width
        m.frames = [[f[c] for c in keep_cols] for f in m.frames]
        m.poses = [m.poses[i] for i in kept]
        for p in m.poses:
            p['parent'] = remap[p['parent']] if p['parent'] >= 0 else -1
    old_names = [j['name'] for j in m.joints]
    m.joints = [{'name': m.joints[i]['name'], 'ch': m.joints[i]['ch'],
                 'parent': remap[m.joints[i]['parent']] if m.joints[i]['parent'] >= 0 else -1} for i in kept]

    removed_names = [old_names[i] for i in removed]
    dropped = []
    if zsk:
        refs = zsk.bone_refs()
        lines = sorted(i for name in removed_names for idx in refs.get(name, {}).values() for i in idx)
        dropped = [zsk.lines[i].strip() for i in lines]
        zsk.drop_lines(lines)
    log('max-bones %d: %d -> %d bones, removed (cheapest first): %s' % (max_bones, n, len(kept), ', '.join(removed_names)))
    for line in dropped:
        log('  dropped .zsk line: ' + line)
    return removed_names, dropped


# ------------------------------------------------------------------------------ 3. triangles

def winding_sign(m):
    """+1 when vertex normals follow cross(b-a, c-a), -1 for the exporter's clockwise files.
    The engine decides the winding with the same vote, so new normals must keep it."""
    pos, nrm = m.array(IQM_POSITION), m.array(IQM_NORMAL)
    if nrm is None:
        return 1
    ccw = cw = 0
    for a, b, c in m.tris:
        g = _cross(_sub(pos[b], pos[a]), _sub(pos[c], pos[a]))
        d = _dot(g, (nrm[a][0] + nrm[b][0] + nrm[c][0], nrm[a][1] + nrm[b][1] + nrm[c][1], nrm[a][2] + nrm[b][2] + nrm[c][2]))
        if d > 0:
            ccw += 1
        elif d < 0:
            cw += 1
    return -1 if cw > ccw else 1


def _plane_quadric(n, p, weight):
    a, b, c = n
    d = -(a * p[0] + b * p[1] + c * p[2])
    return (weight * a * a, weight * a * b, weight * a * c, weight * a * d, weight * b * b,
            weight * b * c, weight * b * d, weight * c * c, weight * c * d, weight * d * d)


def _quadric_error(q, r, p):
    x, y, z = p
    a = [q[i] + r[i] for i in range(10)]
    return (a[0] * x * x + 2 * a[1] * x * y + 2 * a[2] * x * z + 2 * a[3] * x + a[4] * y * y
            + 2 * a[5] * y * z + 2 * a[6] * y + a[7] * z * z + 2 * a[8] * z + a[9])


class _MeshDecimator:
    """Edge collapse on one mesh. Vertices that share a position are one node; every triangle
    corner remembers which input vertex supplies its UV/weights (attr) and which one supplies
    its shading group (nsrc), so no attribute is ever invented."""

    def __init__(self, pos, uv, nrm, bidx, bwgt, tris, posed=(), origins=None):
        self.uv, self.nrm = uv, nrm
        node_of, self.P = {}, []
        first_vertex = []
        self.bones = []                 # node -> {bone: weight}
        self.tnode, self.tattr, self.tnsrc, self.alive = [], [], [], []
        for tri in tris:
            nodes = []
            for v in tri:
                key = pos[v]
                if key not in node_of:
                    node_of[key] = len(self.P)
                    self.P.append(key)
                    first_vertex.append(v)
                    sig = {}
                    if bidx is not None and bwgt is not None:
                        for s in range(4):
                            if bwgt[v][s]:
                                sig[bidx[v][s]] = sig.get(bidx[v][s], 0) + bwgt[v][s]
                    self.bones.append(sig)
                nodes.append(node_of[key])
            self.tnode.append(nodes)
            self.tattr.append(list(tri))
            self.tnsrc.append(list(tri))
            self.alive.append(len(set(nodes)) == 3)     # zero-area input triangles are dropped
        n = len(self.P)
        self.ntris = [set() for _ in range(n)]
        for t, nodes in enumerate(self.tnode):
            if self.alive[t]:
                for x in nodes:
                    self.ntris[x].add(t)
        self.count = sum(self.alive)
        self.dom = [max(sorted(s), key=lambda b: s[b]) if s else -1 for s in self.bones]
        self.domcount = {}
        for x in range(n):
            if self.ntris[x]:
                self.domcount[self.dom[x]] = self.domcount.get(self.dom[x], 0) + 1
        # bone guards: the vertex of each bone that reaches farthest from its joint is pinned, so
        # a limb segment never shrinks to the ring at its joint (and never loses its last vertex)
        self.pinned = set()
        if origins:
            far = {}
            for x in range(n):
                b = self.dom[x]
                if self.ntris[x] and 0 <= b < len(origins):
                    d = _sub(self.P[x], origins[b])
                    if b not in far or _dot(d, d) > far[b][0]:
                        far[b] = (_dot(d, d), x)
            self.pinned = {x for _d, x in far.values()}
        # extent guard: the six extreme vertices stay, so height and footprint survive (feet
        # keep touching the floor) even where the error metric would eat a small part
        live = [x for x in range(n) if self.ntris[x]]
        for k in range(3):
            if live:
                self.pinned.add(min(live, key=lambda x: (self.P[x][k], x)))
                self.pinned.add(min(live, key=lambda x: (-self.P[x][k], x)))
        self.version = [0] * n
        self.relaxed_collapses = 0
        # the error is measured in the bind pose and in every sampled animation pose, so
        # edge loops that only matter once a joint bends are not thrown away
        self.poses = [self.P] + [[frame[v] for v in first_vertex] for frame in posed]
        self.Q = [self._init_quadrics(P) for P in self.poses]

    # -- helpers
    def _uvkey(self, v):
        return self.uv[v] if self.uv is not None else None

    def _same_group(self, a, b):
        return self.nrm is None or a == b or _dot(self.nrm[a], self.nrm[b]) >= NORMAL_GROUP_COS

    def _cross(self, t, P=None):
        a, b, c = ((P or self.P)[x] for x in self.tnode[t])
        return _cross(_sub(b, a), _sub(c, a))

    def _neighbours(self, u):
        """node -> number of triangles on the edge (u, node)"""
        cnt = {}
        for t in self.ntris[u]:
            for x in self.tnode[t]:
                if x != u:
                    cnt[x] = cnt.get(x, 0) + 1
        return cnt

    def _init_quadrics(self, P):
        n = len(P)
        Q = [[0.0] * 10 for _ in range(n)]
        edges = {}
        for t in range(len(self.tnode)):
            if not self.alive[t]:
                continue
            c = self._cross(t, P)
            length = math.sqrt(_dot(c, c))
            nodes = self.tnode[t]
            if length > 0:
                q = _plane_quadric((c[0] / length, c[1] / length, c[2] / length), P[nodes[0]], 0.5 * length)
                for x in nodes:
                    Q[x] = [a + b for a, b in zip(Q[x], q)]
            for k in range(3):
                a, b = nodes[k], nodes[(k + 1) % 3]
                edges.setdefault((min(a, b), max(a, b)), []).append(t)
        for (a, b), ts in sorted(edges.items()):
            weight = 0.0
            if len(ts) != 2:
                weight = BORDER_WEIGHT
            else:
                for x in (a, b):
                    k0, k1 = self.tnode[ts[0]].index(x), self.tnode[ts[1]].index(x)
                    if self._uvkey(self.tattr[ts[0]][k0]) != self._uvkey(self.tattr[ts[1]][k1]):
                        weight = SEAM_WEIGHT
            if not weight:
                continue
            edge = _sub(P[b], P[a])
            for t in ts:        # a plane through the edge, perpendicular to each face on it
                c = _cross(edge, self._cross(t, P))
                length = math.sqrt(_dot(c, c))
                if length > 0:
                    q = _plane_quadric((c[0] / length, c[1] / length, c[2] / length), P[a], weight * _dot(edge, edge))
                    for x in (a, b):
                        Q[x] = [p + r for p, r in zip(Q[x], q)]
        return Q

    def _plan(self, u, v, shared):
        """For every triangle that keeps living after u -> v: the vertices its u corner takes
        over at v. Returns (list of (t, k, attr, nsrc), seam_break)."""
        links = []
        for s in sorted(shared):
            ks, kv = self.tnode[s].index(u), self.tnode[s].index(v)
            links.append((self.tattr[s][ks], self.tattr[s][kv], self.tnsrc[s][ks], self.tnsrc[s][kv]))
        out, seam_break, fallback = [], False, None
        for t in sorted(self.ntris[u] - shared):
            k = self.tnode[t].index(u)
            cu, ns = self.tattr[t][k], self.tnsrc[t][k]
            attr = None
            for au, av, _nu, _nv in links:
                if au == cu:
                    attr = av
                    break
            if attr is None:
                for au, av, _nu, _nv in links:
                    if self._uvkey(au) == self._uvkey(cu):
                        attr = av
                        break
            if attr is None:    # this wedge's chart does not continue along the edge
                seam_break = True
                if fallback is None:
                    fallback = sorted({self.tattr[x][self.tnode[x].index(v)] for x in self.ntris[v]})
                if self.uv is not None:
                    cuv = self.uv[cu]
                    attr = min(fallback, key=lambda c: ((self.uv[c][0] - cuv[0]) ** 2 + (self.uv[c][1] - cuv[1]) ** 2, c))
                else:
                    attr = fallback[0]
            for _au, _av, nu, nv in links:
                if self._same_group(nu, ns):
                    ns = nv
                    break
            out.append((t, k, attr, ns))
        return out, seam_break

    def cost(self, u, v, level):
        """Cost of moving node u onto node v, or None when the collapse is not allowed."""
        shared = self.ntris[u] & self.ntris[v]
        if not shared or len(shared) > 2:
            return None
        if len(self.ntris[u]) == len(shared) and len(self.ntris[v]) == len(shared):
            return None                                 # last triangles of a detached part
        nu, nv = self._neighbours(u), self._neighbours(v)
        thirds = {x for t in shared for x in self.tnode[t] if x != u and x != v}
        if {x for x in nu if x in nv} != thirds:
            return None                                 # would pinch the surface (link condition)
        if level < 2 and (u in self.pinned or (self.dom[u] != self.dom[v] and self.domcount.get(self.dom[u], 0) <= 1)):
            return None                                 # bone guard: farthest / last vertex of a bone
        pu, pv = self.P[u], self.P[v]
        area, penalty = 0.0, 0.0
        for t in self.ntris[u]:
            old = self._cross(t)
            old_len = math.sqrt(_dot(old, old))
            area += 0.5 * old_len
            if t in shared:
                continue
            a, b, c = (pv if x == u else self.P[x] for x in self.tnode[t])
            new = _cross(_sub(b, a), _sub(c, a))
            new_len = math.sqrt(_dot(new, new))
            if new_len <= 1e-9 * (old_len + 1e-30) or new_len < 1e-12:
                return None                             # degenerate triangle
            if old_len > 0 and _dot(old, new) < FLIP_COS * old_len * new_len:
                if level < 1:
                    return None                         # face would flip or fold
                penalty += FLIP_PENALTY
        _plan, seam_break = self._plan(u, v, shared)
        if seam_break:
            penalty += SEAM_PENALTY
        if len(shared) == 2 and any(c == 1 for c in nu.values()):
            penalty += BORDER_PENALTY                   # border vertex leaving the border
        if self.bones[u] or self.bones[v]:
            overlap = sum(min(w, self.bones[v].get(b, 0)) for b, w in self.bones[u].items()) / 255.0
            penalty += SKIN_PENALTY * (1.0 - overlap)
        d = _sub(pv, pu)
        len2 = _dot(d, d)
        error = sum(max(0.0, _quadric_error(Q[u], Q[v], P[v])) for Q, P in zip(self.Q, self.poses)) / len(self.poses)
        return error + len2 * (area * penalty + 1e-9)

    def collapse(self, u, v):
        shared = self.ntris[u] & self.ntris[v]
        plan, _seam = self._plan(u, v, shared)
        for t in shared:
            self.alive[t] = False
            for x in self.tnode[t]:
                self.ntris[x].discard(t)
        self.count -= len(shared)
        for t, k, attr, ns in plan:
            self.tnode[t][k] = v
            self.tattr[t][k] = attr
            self.tnsrc[t][k] = ns
            self.ntris[v].add(t)
        self.ntris[u] = set()
        for Q in self.Q:
            Q[v] = [a + b for a, b in zip(Q[v], Q[u])]
        self.domcount[self.dom[u]] -= 1

    def run(self, target):
        level = 0
        while self.count > target:
            heap = []
            for u in range(len(self.P)):
                for v in sorted(self._neighbours(u)):
                    c = self.cost(u, v, level)
                    if c is not None:
                        heap.append((c, u, v, self.version[u], self.version[v]))
            heapq.heapify(heap)
            while heap and self.count > target:
                c, u, v, vu, vv = heapq.heappop(heap)
                if vu != self.version[u] or vv != self.version[v]:
                    continue
                self.collapse(u, v)
                if level:
                    self.relaxed_collapses += 1
                ring = sorted(self._neighbours(v))
                # nodes that lost a triangle without being neighbours of v cannot exist: every
                # touched triangle now hangs on v, so v and its ring cover all changed edges
                for x in [v] + ring:
                    self.version[x] += 1
                pairs = set()
                for x in [v] + ring:
                    for y in self._neighbours(x):
                        pairs.add((x, y))
                        pairs.add((y, x))
                for a, b in sorted(pairs):
                    c = self.cost(a, b, level)
                    if c is not None:
                        heapq.heappush(heap, (c, a, b, self.version[a], self.version[b]))
            if self.count > target:
                level += 1
                if level > 2:
                    break
        return self.count <= target

    def result(self, sign):
        """(triangles as corner keys, vertex list): a vertex is (attr input vertex, normal)."""
        corners = {}
        for t in range(len(self.tnode)):
            if self.alive[t]:
                for k in range(3):
                    corners.setdefault(self.tnode[t][k], []).append((t, k))
        normal_of = {}
        for node in sorted(corners):
            groups = []                 # [representative nsrc, [corners]]
            for t, k in corners[node]:
                ns = self.tnsrc[t][k]
                for g in groups:
                    if self._same_group(g[0], ns):
                        g[1].append((t, k))
                        break
                else:
                    groups.append([ns, [(t, k)]])
            for rep, members in groups:
                normal = None
                if self.nrm is not None:
                    s = [0.0, 0.0, 0.0]
                    for t, _k in members:
                        c = self._cross(t)
                        s = [s[0] + c[0], s[1] + c[1], s[2] + c[2]]
                    length = math.sqrt(_dot(s, s))
                    if length > 1e-20:
                        normal = tuple(struct.unpack('<3f', struct.pack('<3f', *(sign * x / length for x in s))))
                    else:
                        normal = self.nrm[rep]
                for t, k in members:
                    normal_of[(t, k)] = normal
        verts, index, tris = [], {}, []
        for t in range(len(self.tnode)):
            if not self.alive[t]:
                continue
            tri = []
            for k in range(3):
                key = (self.tattr[t][k], normal_of[(t, k)])
                if key not in index:
                    index[key] = len(verts)
                    verts.append(key)
                tri.append(index[key])
            tris.append(tuple(tri))
        return tris, verts


def skinned_positions(m, frame):
    """Vertex positions of one animation frame (linear blend skinning, as the engine does)."""
    pos, bi, bw = m.array(IQM_POSITION), m.array(IQM_BLENDINDEXES), m.array(IQM_BLENDWEIGHTS)
    invbind = [_mat_invert(x) for x in world_matrices(m, [j['ch'] for j in m.joints])]
    skin = [_mat_mul(w, ib) for w, ib in zip(world_matrices(m, frame_channels(m, frame)), invbind)]
    out = []
    for (x, y, z), idx, wgt in zip(pos, bi, bw):
        sx = sy = sz = 0.0
        for k in range(4):
            if wgt[k]:
                s, w = skin[idx[k]], wgt[k] / 255.0
                sx += w * (s[0] * x + s[1] * y + s[2] * z + s[3])
                sy += w * (s[4] * x + s[5] * y + s[6] * z + s[7])
                sz += w * (s[8] * x + s[9] * y + s[10] * z + s[11])
        out.append((sx, sy, sz))
    return out


def sample_poses(m, count=POSE_SAMPLES):
    """Skinned vertex positions of up to `count` frames spread evenly over the frame list."""
    if not m.frames or not m.joints or m.array(IQM_BLENDINDEXES) is None or m.array(IQM_BLENDWEIGHTS) is None:
        return []
    n = len(m.frames)
    picks = sorted({(i * (n - 1)) // max(1, count - 1) for i in range(min(count, n))})
    return [skinned_positions(m, f) for f in picks]


def mesh_budgets(counts, total_budget):
    """Proportional share of the budget per mesh (largest remainder); a mesh that has
    triangles never drops to zero."""
    total = sum(counts)
    if total <= total_budget:
        return list(counts)
    exact = [c * total_budget / total for c in counts]
    out = [int(x) for x in exact]
    order = sorted(range(len(counts)), key=lambda i: (-(exact[i] - out[i]), i))
    for i in order[:total_budget - sum(out)]:
        out[i] += 1
    for i, c in enumerate(counts):
        floor = min(c, 1)
        while out[i] < floor:
            donor = max(range(len(counts)), key=lambda j: (out[j], -j))
            if out[donor] <= 1:
                raise CookError('--max-tris %d is too small for %d meshes' % (total_budget, len(counts)))
            out[donor] -= 1
            out[i] += 1
    return out


def decimate(m, max_tris, log):
    if len(m.tris) <= max_tris:
        return False
    if max_tris < 1:
        raise CookError('--max-tris must be at least 1')
    pos, uv, nrm = m.array(IQM_POSITION), m.array(IQM_TEXCOORD), m.array(IQM_NORMAL)
    bidx, bwgt = m.array(IQM_BLENDINDEXES), m.array(IQM_BLENDWEIGHTS)
    meshes = m.meshes
    if not meshes:
        meshes = [{'name': '', 'material': '', 'first_vertex': 0, 'num_vertices': m.num_vertices,
                   'first_triangle': 0, 'num_triangles': len(m.tris)}]
    elif sum(x['num_triangles'] for x in meshes) != len(m.tris):
        raise CookError('meshes do not cover every triangle, cannot decimate')
    sign = winding_sign(m)
    posed = sample_poses(m)
    origins = [(w[3], w[7], w[11]) for w in world_matrices(m, [j['ch'] for j in m.joints])] if bidx is not None else None
    budgets = mesh_budgets([x['num_triangles'] for x in meshes], max_tris)
    new_tris, new_src, new_normals = [], [], []         # per output vertex: input vertex, normal
    for mesh, budget in zip(meshes, budgets):
        first, count = mesh['first_triangle'], mesh['num_triangles']
        tris = m.tris[first:first + count]
        base, tri_base = len(new_src), len(new_tris)
        if count <= budget:
            used = sorted({v for t in tris for v in t})
            index = {v: base + i for i, v in enumerate(used)}
            new_src.extend(used)
            new_normals.extend(nrm[v] if nrm is not None else None for v in used)
            new_tris.extend(tuple(index[v] for v in t) for t in tris)
        else:
            dec = _MeshDecimator(pos, uv, nrm, bidx, bwgt, tris, posed, origins)
            if not dec.run(budget):
                raise CookError('mesh %s: stuck at %d triangles, budget %d (topology or bone guards block '
                                'further collapses)' % (mesh['name'], dec.count, budget))
            out_tris, verts = dec.result(sign)
            index, remap = {}, []           # input vertices that were exact copies collapse into one
            for v, normal in verts:
                key = (tuple(a['data'][v] for a in m.arrays if a['type'] != IQM_NORMAL), normal)
                if key not in index:
                    index[key] = len(new_src)
                    new_src.append(v)
                    new_normals.append(normal)
                remap.append(index[key])
            seen, dupes = set(), 0          # same positions, same winding: a true duplicate
            for t in out_tris:
                tri = tuple(remap[i] for i in t)
                corners = [pos[new_src[i]] for i in tri]
                k = corners.index(min(corners))
                key = tuple(corners[k:] + corners[:k])
                if key in seen:
                    dupes += 1
                    continue
                seen.add(key)
                new_tris.append(tri)
            if dupes:
                log('max-tris: mesh %s: %d duplicate triangle(s) removed' % (mesh['name'], dupes))
            note = ', %d collapses needed the relaxed pass' % dec.relaxed_collapses if dec.relaxed_collapses else ''
            log('max-tris: mesh %s %d -> %d triangles (budget %d)%s' % (mesh['name'], count, len(new_tris) - tri_base, budget, note))
        mesh.update(first_vertex=base, num_vertices=len(new_src) - base,
                    first_triangle=tri_base, num_triangles=len(new_tris) - tri_base)
    for a in m.arrays:
        if a['type'] == IQM_NORMAL:
            a['data'] = list(new_normals)
        else:
            a['data'] = [a['data'][v] for v in new_src]
    log('max-tris %d: %d -> %d triangles, %d -> %d vertices' % (max_tris, len(m.tris), len(new_tris), m.num_vertices, len(new_src)))
    m.tris = new_tris
    m.num_vertices = len(new_src)
    return True


# ------------------------------------------------------------------------------ 4. frames
#
# How the engine turns (num frames, fps, loop) into time (fps is a float32, the .zsk value wins):
#   loop      period = num / fps                    ZS_EvalAnim fmod, zskel_eval_pose, events
#   one-shot  ends at (num - 1) / fps               ZS_EvalAnim / zskel_eval_pose clamp
#   event     fires at frame / fps                  ZS_RunEvents, zskel_events_between
#   hand-off  min(0.55, 0.27 * num / fps, ragdoll event time)      ZR_HandoffTime
# Resampling keeps the first two exactly (to float32 rounding of fps). The hand-off default uses
# num / fps on a one-shot, which cannot stay equal together with (num - 1) / fps once num
# changes; it moves by the factor num' (num - 1) / (num (num' - 1)) and is printed in the log.

def _f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def sequence_duration(num, fps, loop):
    """Seconds one pass takes in the engine: loop period, or the time a one-shot reaches its last frame."""
    return (num if loop else num - 1) / fps


def handoff_time(num, fps, ragdoll_frame=None):
    """ZR_HandoffTime of r_skel.c."""
    default = min(0.55, 0.27 * num / fps)
    return default if ragdoll_frame is None else min(default, ragdoll_frame / fps)


def fps_text(value):
    """Shortest decimal text that the engine's strtod + float cast reads back as this float32."""
    for digits in range(1, 18):
        text = '%.*g' % (digits, value)
        if 'e' not in text and _f32(float(text)) == value:
            return text
    return '%.9f' % value


def resampled_count(num, step):
    """N' = max(2, round(N / S)), never more frames than the source has."""
    return num if num < 2 else min(num, max(2, int(num / step + 0.5)))


def _lerp_pose(a, b, num, den):
    """Engine interpolation (ZS_LerpTRS / zero_skel interpolate) at t = num / den of two channel sets."""
    if num == 0:
        return list(a)
    t = num / den
    out = [a[i] + (b[i] - a[i]) * t for i in range(10)]
    sign = -1.0 if a[3] * b[3] + a[4] * b[4] + a[5] * b[5] + a[6] * b[6] < 0 else 1.0
    q = [a[i] + (b[i] * sign - a[i]) * t for i in range(3, 7)]
    length = math.sqrt(sum(c * c for c in q))
    out[3:7] = [c / length for c in q] if length > 0 else a[3:7]
    return out


def _quantise(m, decoded):
    """Channel offsets/scales recomputed from the decoded frames, then the ushort stream (as the
    exporter does: a channel that never moves is stored in the pose offset only)."""
    for j, p in enumerate(m.poses):
        mask, offsets, scales = 0, [0.0] * 10, [0.0] * 10
        for c in range(10):
            lo = min(f[j][c] for f in decoded)
            hi = max(f[j][c] for f in decoded)
            offsets[c] = _f32(lo)
            if hi - lo > 1e-6:
                scale = _f32((hi - offsets[c]) / 65535.0)
                if scale > 0:
                    mask |= 1 << c
                    scales[c] = scale
        p.update(mask=mask, offsets=offsets, scales=scales)
    if m.poses and not any(p['mask'] for p in m.poses):
        m.poses[0]['mask'] = 1          # the loaders expect at least one frame channel
    frames = []
    for f in decoded:
        row = []
        for j, p in enumerate(m.poses):
            for c in range(10):
                if p['mask'] >> c & 1:
                    scale = p['scales'][c]
                    row.append(max(0, min(65535, int(math.floor((f[j][c] - p['offsets'][c]) / scale + 0.5)))) if scale else 0)
        frames.append(row)
    m.frames = frames


def _sequence_table(m, zsk):
    """name -> (loop, effective fps as float32, fps token or None): the .zsk line overrides the IQM record."""
    table = {a['name']: [bool(a['flags'] & 1), _f32(a['fps']), None] for a in m.anims}
    if zsk:
        for i, tok in zsk.entries():
            if tok[0][0] == 'sequence' and len(tok) >= 4 and tok[2][0] == 'fps' and tok[1][0] in table:
                table[tok[1][0]] = [any(t[0] == 'loop' for t in tok[4:]), _f32(float(tok[3][0])), (i, tok[3])]
    return table


def resample_frames(m, zsk, step, log):
    """Every sequence of N frames becomes N' = max(2, round(N / S)) frames, sampled from the source
    animation exactly as the engine would interpolate it, and fps is rescaled so the loop period
    (N / fps) or the one-shot end time ((N - 1) / fps) is unchanged. Events move to the nearest
    cooked frame (ties earlier), never past the last frame."""
    if step <= 1 or not m.anims or not m.frames:
        return False
    counts = [resampled_count(a['num'], step) for a in m.anims]
    if all(n == a['num'] for n, a in zip(counts, m.anims)):
        return False
    table = _sequence_table(m, zsk)
    source = [frame_channels(m, f) for f in range(len(m.frames))]
    joints = range(len(m.poses))
    decoded, ratios = [], {}
    for a, n2 in zip(m.anims, counts):
        n, first = a['num'], a['first']
        loop, fps, _tok = table[a['name']]
        num, den = (n2, n) if loop else (n2 - 1, n - 1)         # fps' = fps * num / den
        new_first = len(decoded)
        previous = None
        for k in range(n2):
            if n2 == n:
                pose = [list(source[first + k][j]) for j in joints]
            else:
                pos = k * den                                   # source frame = pos / num, exact integers
                i0, rem = pos // num, pos % num
                i1 = (i0 + 1) % n if loop else min(i0 + 1, n - 1)
                pose = [_lerp_pose(source[first + i0][j], source[first + i1][j], rem, num) for j in joints]
                if previous:                                    # keep quaternions on one hemisphere
                    for j in joints:
                        if sum(pose[j][c] * previous[j][c] for c in range(3, 7)) < 0:
                            pose[j][3:7] = [-c for c in pose[j][3:7]]
            decoded.append(pose)
            previous = pose
        if n2 != n:
            new_fps = _f32(fps * num / den)
            a['fps'] = new_fps if _f32(a['fps']) == fps else _f32(a['fps'] * num / den)
            ratios[a['name']] = (num, den, n, n2, fps, new_fps, loop)
            log('frame-step %d: %s %d -> %d frames, fps %s -> %s, %s %.6fs -> %.6fs' % (
                step, a['name'], n, n2, fps_text(fps), fps_text(new_fps), 'loop period' if loop else 'duration',
                sequence_duration(n, fps, loop), sequence_duration(n2, new_fps, loop)))
        a.update(first=new_first, num=n2)
    if len({f for a in m.anims for f in range(a['first'], a['first'] + a['num'])}) != len(decoded):
        raise CookError('frame-step: internal frame layout error')
    _quantise(m, decoded)
    if zsk:
        ragdoll = {}
        for i, tok in list(zsk.entries()):
            name = tok[1][0] if len(tok) > 1 else None
            if name not in ratios:
                continue
            num, den, n, n2, fps, new_fps, loop = ratios[name]
            if tok[0][0] == 'sequence' and table[name][2] is not None and table[name][2][0] == i:
                zsk.replace_token(i, tok[3], fps_text(new_fps))
            elif tok[0][0] == 'event' and len(tok) >= 4:
                frame = int(tok[2][0])
                new = min(n2 - 1, (2 * frame * num + den - 1) // (2 * den))     # nearest, ties earlier
                off = abs(new - frame * num / den)
                log('  event %s %s: frame %d -> %d (%.4fs -> %.4fs)%s' % (
                    name, tok[3][0], frame, new, frame / fps, new / new_fps,
                    '  WARNING: more than half a cooked frame from the original time' if off > 0.5 + 1e-9 else ''))
                zsk.replace_token(i, tok[2], str(new))
                if tok[3][0] == 'ragdoll' and name not in ragdoll:
                    ragdoll[name] = (frame, new)
        for name, (num, den, n, n2, fps, new_fps, loop) in sorted(ratios.items()):
            if not loop and name in ragdoll:
                log('  %s ragdoll hand-off (ZR_HandoffTime): %.4fs -> %.4fs' % (
                    name, handoff_time(n, fps, ragdoll[name][0]), handoff_time(n2, new_fps, ragdoll[name][1])))
    return True


def validate_zsk(m, zsk, log):
    """Names the engine could not resolve are an error (zskel_parse_zsk would reject the whole
    file); an event frame past the end of its sequence is clamped with a warning."""
    bones = {j['name'] for j in m.joints}
    anims = {a['name']: a for a in m.anims}
    for i, tok in list(zsk.entries()):
        kind, where = tok[0][0], '.zsk line %d' % (i + 1)
        at = ZSK_BONE_TOKEN.get(kind)
        if at is not None:
            if len(tok) <= at:
                raise CookError('%s: %s line without a bone name' % (where, kind))
            if tok[at][0] not in bones:
                raise CookError('%s: %s names unknown bone %r' % (where, kind, tok[at][0]))
        elif kind in ('sequence', 'event'):
            if len(tok) < 4:
                raise CookError('%s: incomplete %s line' % (where, kind))
            if tok[1][0] not in anims:
                raise CookError('%s: %s names unknown sequence %r' % (where, kind, tok[1][0]))
            if kind == 'sequence':
                try:
                    fps = float(tok[3][0]) if tok[2][0] == 'fps' else -1.0
                except ValueError:
                    fps = -1.0
                if not (0 < fps <= 1e10):
                    raise CookError('%s: sequence %s needs "fps <positive number>"' % (where, tok[1][0]))
            else:
                if not tok[2][0].isdigit():
                    raise CookError('%s: event frame %r is not a non-negative integer' % (where, tok[2][0]))
                last = anims[tok[1][0]]['num'] - 1
                if int(tok[2][0]) > last:
                    log('WARNING: %s: event %s %s frame %s is past the last frame, clamped to %d'
                        % (where, tok[1][0], tok[3][0], tok[2][0], last))
                    zsk.replace_token(i, tok[2], str(last))


# ------------------------------------------------------------------------------ pipeline

def stats(m, size=None):
    return {'triangles': len(m.tris), 'vertices': m.num_vertices, 'bones': len(m.joints),
            'max_weights': max_weights_per_vertex(m), 'frames': len(m.frames), 'sequences': len(m.anims),
            'file_size': size}


def cook(data, zsk_text=None, rung=None, max_weights=None, max_bones=None, max_tris=None, frame_step=None,
         drop_zsk=(), log=None):
    """Cook IQM bytes (+ optional .zsk text). Returns (iqm bytes, zsk text or None, info dict).
    Explicit limits override the rung table; with a rung, satisfied operations are skipped."""
    log = log or (lambda _msg: None)
    m = read_iqm(data)
    zsk = Zsk(zsk_text) if zsk_text is not None else None
    if zsk:
        validate_zsk(m, zsk, log)
    if getattr(m, 'dropped_extensions', 0):
        log('note: %d IQM extension block(s) are not carried over' % m.dropped_extensions)
    for kind in drop_zsk:
        if kind not in ZSK_DROPPABLE:
            raise CookError('--drop-zsk: unknown line kind %r (choose from %s)' % (kind, ','.join(ZSK_DROPPABLE)))
    if rung is not None:
        if rung not in RUNGS:
            raise CookError('unknown rung %r (0..%d)' % (rung, max(RUNGS)))
        budget = RUNGS[rung]
        max_weights = budget['weights'] if max_weights is None else max_weights
        max_bones = budget['bones'] if max_bones is None else max_bones
        max_tris = budget['tris'] if max_tris is None else max_tris
        frame_step = budget['frame_step'] if frame_step is None else frame_step
    before = stats(m, len(data))
    info = {'before': before, 'removed_bones': [], 'dropped_zsk': [], 'applied': []}
    skinned = False
    if max_weights is not None:
        if not 1 <= max_weights <= 4:
            raise CookError('--max-weights must be 1..4')
        if before['max_weights'] > max_weights and limit_weights(m, max_weights, log):
            skinned = True
            info['applied'].append('max-weights')
        else:
            log('max-weights %d: already satisfied, skipped' % max_weights)
    if max_bones is not None:
        if len(m.joints) > max_bones:
            info['removed_bones'], info['dropped_zsk'] = reduce_bones(m, zsk, max_bones, tuple(drop_zsk), log)
            skinned = True
            info['applied'].append('max-bones')
        else:
            log('max-bones %d: already satisfied, skipped' % max_bones)
    if max_tris is not None:
        if decimate(m, max_tris, log):
            skinned = True
            info['applied'].append('max-tris')
        else:
            log('max-tris %d: already satisfied, skipped' % max_tris)
    if frame_step is not None:
        if frame_step < 1:
            raise CookError('--frame-step must be at least 1')
        if resample_frames(m, zsk, frame_step, log):
            skinned = True              # frames changed: bounds are recomputed
            info['applied'].append('frame-step')
        else:
            log('frame-step %d: nothing to do, skipped' % frame_step)
    if skinned and (m.bounds or m.frames):
        m.bounds = compute_bounds(m)
    out = write_iqm(m)
    info['after'] = stats(m, len(out))
    info['protected'] = protected_bones(read_iqm(data), Zsk(zsk_text) if zsk_text is not None else None)[0]
    return out, (zsk.text() if zsk else None), info


def format_report(info):
    b, a = info['before'], info['after']
    rows = [('triangles', 'triangles'), ('vertices', 'vertices'), ('bones', 'bones'),
            ('max weights/vertex', 'max_weights'), ('frames', 'frames'), ('file size (bytes)', 'file_size')]
    lines = ['%-20s %10s %10s' % ('', 'before', 'after')]
    lines += ['%-20s %10d %10d' % (label, b[key], a[key]) for label, key in rows]
    if info['removed_bones']:
        lines.append('removed bones: ' + ', '.join(info['removed_bones']))
    lines.append('dropped .zsk lines: %d' % len(info['dropped_zsk']))
    return '\n'.join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description='Cook an IQM v2 model (+ .zsk) down to a Zero Engine power-scale budget.')
    ap.add_argument('input', help='source .iqm')
    ap.add_argument('output', help='cooked .iqm (the .zsk is written next to it with the same stem)')
    ap.add_argument('--zsk', help='source .zsk (default: same stem as the input, if it exists)')
    ap.add_argument('--out-zsk', help='cooked .zsk path (default: same stem as the output)')
    ap.add_argument('--rung', type=int, choices=sorted(RUNGS), help='apply this rung\'s budget: ' + '; '.join(
        '%d = %d tris, %d bones, %d weights, frame step %d' % (r, b['tris'], b['bones'], b['weights'], b['frame_step'])
        for r, b in sorted(RUNGS.items())))
    ap.add_argument('--max-weights', type=int, metavar='K', help='bone weights per vertex, 1..4')
    ap.add_argument('--max-bones', type=int, metavar='N', help='at most N bones')
    ap.add_argument('--drop-zsk', default='', metavar='KINDS', help='comma list of .zsk line kinds that may be dropped '
                    'with their bone when protected bones exceed --max-bones (%s)' % ','.join(ZSK_DROPPABLE))
    ap.add_argument('--max-tris', type=int, metavar='T', help='at most T triangles in the whole model')
    ap.add_argument('--frame-step', type=int, metavar='S', help='resample every sequence to max(2, round(N / S)) '
                    'frames; fps is rescaled so loop periods and one-shot durations do not change')
    ap.add_argument('--report', action='store_true', help='print before/after counts')
    ap.add_argument('--quiet', action='store_true', help='do not print the per-operation log')
    args = ap.parse_args(argv)

    zsk_path = args.zsk or os.path.splitext(args.input)[0] + '.zsk'
    if args.zsk and not os.path.isfile(zsk_path):
        ap.error('no such .zsk: ' + zsk_path)
    try:
        with open(args.input, 'rb') as f:
            data = f.read()
        zsk_text = None
        if os.path.isfile(zsk_path):
            with open(zsk_path, 'r', encoding='utf-8', newline='') as f:
                zsk_text = f.read()
        out, zsk_out, info = cook(data, zsk_text, rung=args.rung, max_weights=args.max_weights, max_bones=args.max_bones,
                                  max_tris=args.max_tris, frame_step=args.frame_step,
                                  drop_zsk=[k for k in args.drop_zsk.split(',') if k], 
                                  log=(lambda _m: None) if args.quiet else print)
    except UnicodeDecodeError as exc:
        print('zcook_iqm: error: %s is not valid UTF-8 (%s)' % (zsk_path, exc.reason), file=sys.stderr)
        return 2
    except (CookError, OSError, struct.error) as exc:
        print('zcook_iqm: error: %s' % exc, file=sys.stderr)
        return 2
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, 'wb') as f:
        f.write(out)
    if zsk_out is not None:
        out_zsk = args.out_zsk or os.path.splitext(args.output)[0] + '.zsk'
        with open(out_zsk, 'w', encoding='utf-8', newline='') as f:
            f.write(zsk_out)
    if args.report:
        print(format_report(info))
    return 0


if __name__ == '__main__':
    sys.exit(main())

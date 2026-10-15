#!/usr/bin/env python3
"""Quake IDPO v6 endpoint QEM LOD builder. Python 3 + NumPy only.

All poses contribute to QEM; topology is shared by every pose. Skin/frame
metadata is preserved byte for byte. Reports measure vertex-correspondence
displacement, not surface Hausdorff distance. No engine or external tool runs.
GPL-2.0-or-later, Zero Engine project, 2026.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import heapq
import math
from pathlib import Path, PurePosixPath
import re
import struct
import sys

import numpy as np

HEADER = struct.Struct('<4si3f3ff3f8if')
STVERT = struct.Struct('<3i')
TRIANGLE = struct.Struct('<4i')
I32 = struct.Struct('<i')


class FormatError(ValueError):
    """An incomplete or unsupported MDL/PAK."""


class Reader:
    def __init__(self, data: bytes):
        self.data, self.pos = data, 0

    def take(self, size: int) -> bytes:
        if size < 0 or size > len(self.data) - self.pos:
            raise FormatError(f'truncated data at byte {self.pos}, need {size}')
        result = self.data[self.pos:self.pos + size]
        self.pos += size
        return result

    def integer(self) -> int:
        return I32.unpack(self.take(4))[0]

    def count(self, label: str, minimum_bytes: int) -> int:
        value = self.integer()
        if value <= 0 or value > (len(self.data) - self.pos) // minimum_bytes:
            raise FormatError(f'invalid {label}: {value}')
        return value

    def intervals(self, count: int) -> bytes:
        raw = self.take(4 * count)
        values = struct.unpack(f'<{count}f', raw)
        if any(not math.isfinite(v) or v <= 0 for v in values):
            raise FormatError('non-positive/non-finite group interval')
        # MDL group intervals are cumulative, not per-frame durations.
        if any(b <= a for a, b in zip(values, values[1:])):
            raise FormatError('group intervals must be strictly increasing')
        return raw


@dataclass
class Pose:
    metadata: bytes                 # bboxmin, bboxmax, name (24 bytes)
    vertices: bytes                 # trivertx: xyz bytes and normal index


@dataclass
class Frame:
    prefix: bytes                   # type; for groups: count, bounds, intervals
    poses: list[Pose]


@dataclass
class Model:
    header: bytes
    skins: bytes                    # complete single/group skin records
    stverts: list[tuple[int, int, int]]
    triangles: list[tuple[int, int, int, int]]
    frames: list[Frame]
    trailer: bytes = b''            # preserve unknown trailing bytes on roundtrip

    @property
    def poses(self) -> list[Pose]:
        return [pose for frame in self.frames for pose in frame.poses]

    def positions(self) -> np.ndarray:
        fields = HEADER.unpack(self.header)
        packed = np.frombuffer(b''.join(p.vertices for p in self.poses), np.uint8)
        xyz = packed.reshape(len(self.poses), len(self.stverts), 4)[..., :3]
        return xyz.astype(np.float64) * np.array(fields[2:5]) + np.array(fields[5:8])

    def to_bytes(self) -> bytes:
        header = bytearray(self.header)
        struct.pack_into('<2i', header, 60, len(self.stverts), len(self.triangles))
        chunks = [bytes(header), self.skins]
        chunks.extend(STVERT.pack(*st) for st in self.stverts)
        chunks.extend(TRIANGLE.pack(*tri) for tri in self.triangles)
        for frame in self.frames:
            chunks.append(frame.prefix)
            for pose in frame.poses:
                if len(pose.vertices) != 4 * len(self.stverts):
                    raise FormatError('inconsistent pose vertex count')
                chunks.extend((pose.metadata, pose.vertices))
        chunks.append(self.trailer)
        return b''.join(chunks)


def read_mdl(data: bytes) -> Model:
    r = Reader(data)
    header = r.take(HEADER.size)
    fields = HEADER.unpack(header)
    if fields[:2] != (b'IDPO', 6):
        raise FormatError('expected Quake IDPO version 6')
    if not all(math.isfinite(v) for v in (*fields[2:12], fields[-1])):
        raise FormatError('non-finite MDL header')
    nskins, width, height, nverts, ntris, nframes = fields[12:18]
    if min(nskins, width, height, nverts, ntris, nframes) <= 0:
        raise FormatError('non-positive MDL dimensions/counts')
    # Bounds derived from file size keep corrupt counts from allocating huge arrays.
    if (nskins * (4 + width * height) + nverts * 12 + ntris * 16 +
            nframes * (4 + 24 + nverts * 4) > len(data) - HEADER.size):
        raise FormatError('MDL counts exceed available data')
    skin_start = r.pos
    for _ in range(nskins):
        kind = r.integer()
        if kind == 0:
            r.take(width * height)
        elif kind == 1:
            count = r.count('skin group count', 4 + width * height)
            r.intervals(count)
            r.take(count * width * height)
        else:
            raise FormatError(f'unsupported skin type {kind}')
    skins = data[skin_start:r.pos]
    stverts = [STVERT.unpack(r.take(12)) for _ in range(nverts)]
    triangles = [TRIANGLE.unpack(r.take(16)) for _ in range(ntris)]
    if any(v < 0 or v >= nverts for tri in triangles for v in tri[1:]):
        raise FormatError('triangle vertex outside vertex table')
    frames = []
    for _ in range(nframes):
        start = r.pos
        kind = r.integer()
        if kind == 0:
            count = 1
        elif kind == 1:
            count = r.count('frame group count', 4 + 24 + nverts * 4)
            r.take(8)              # group bounds, preserved unchanged
            r.intervals(count)
        else:
            raise FormatError(f'unsupported frame type {kind}')
        prefix = data[start:r.pos]
        poses = []
        for _ in range(count):
            metadata = r.take(24)
            vertices = r.take(nverts * 4)
            if any(n >= 162 for n in vertices[3::4]):
                raise FormatError('normal index outside Quake normal table')
            poses.append(Pose(metadata, vertices))
        frames.append(Frame(prefix, poses))
    return Model(header, skins, stverts, triangles, frames, data[r.pos:])


def read_pak(path: Path, member: str) -> bytes:
    """Read exactly one named PAK entry, without extracting paths to disk."""
    wanted = member.replace('\\', '/')
    pure = PurePosixPath(wanted)
    if pure.is_absolute() or '..' in pure.parts or ':' in wanted:
        raise FormatError('PAK member must be a relative game path')
    with path.open('rb') as f:
        size = f.seek(0, 2)
        f.seek(0)
        raw = f.read(12)
        if len(raw) != 12:
            raise FormatError('truncated PAK header')
        magic, offset, length = struct.unpack('<4sii', raw)
        if (magic != b'PACK' or offset < 12 or length < 0 or length % 64 or
                offset + length > size):
            raise FormatError('invalid PAK directory')
        f.seek(offset)
        directory = f.read(length)
        matches = []
        for pos in range(0, length, 64):
            rawname, start, count = struct.unpack_from('<56sii', directory, pos)
            name = rawname.split(b'\0', 1)[0].decode('ascii', errors='replace')
            if start < 0 or count < 0 or start + count > size:
                raise FormatError(f'out-of-range PAK member: {name}')
            if name == wanted:
                matches.append((start, count))
        if len(matches) != 1:
            raise FormatError(f'{wanted}: expected one PAK entry, found {len(matches)}')
        start, count = matches[0]
        f.seek(start)
        data = f.read(count)
        if len(data) != count:
            raise FormatError('truncated PAK member')
        return data


class Simplifier:
    """Accumulated Garland-Heckbert quadrics, evaluated at edge endpoints.

    Quadrics are separate for EVERY animation pose. An endpoint is evaluated
    at its own position in each pose, then errors are summed. We never average
    the animation into one static mesh. A heap and local adjacency updates
    avoid rescanning all edges after each collapse.
    """
    UV_WEIGHT = 16.0

    def __init__(self, model: Model):
        self.model = model
        self.xyz = model.positions()              # [pose, vertex, xyz]
        self.nv = len(model.stverts)
        self.tris = np.array([t[1:] for t in model.triangles], dtype=np.int64)
        self.front = np.array([t[0] for t in model.triangles], dtype=np.int64)
        self.st = np.array(model.stverts, dtype=np.int64)
        self.alive = np.ones(len(self.tris), dtype=bool)
        self.parent = np.arange(self.nv)
        self.version = np.zeros(self.nv, dtype=np.int64)
        self.adj = [set() for _ in range(self.nv)]
        self.heap = []
        self.collapses = 0
        self.rejections = 0
        self.input_degenerates = 0
        self.locked = set()
        p = self.xyz[:, self.tris]
        normals = np.cross(p[:, :, 1] - p[:, :, 0], p[:, :, 2] - p[:, :, 0])
        lengths = np.linalg.norm(normals, axis=2)
        self.eps = max(float(np.ptp(self.xyz, axis=1).max()) ** 2 * 1e-12, 1e-14)
        self.reference_normals = normals[0].copy()
        self.reference_areas = lengths.copy()
        seen = set()
        for tid, tri in enumerate(self.tris):
            key = tuple(sorted(tri))
            if len(set(tri)) != 3 or lengths[0, tid] <= self.eps or key in seen:
                self.alive[tid] = False
                self.input_degenerates += 1
                continue
            seen.add(key)
            for v in tri:
                self.adj[v].add(tid)
        if not self.alive.any():
            raise FormatError('model has no non-degenerate frame-0 triangles')
        self.count = int(self.alive.sum())
        self.q = np.zeros((self.nv, len(self.xyz), 4, 4), dtype=np.float64)
        for tid in np.flatnonzero(self.alive):
            unit = normals[:, tid] / np.maximum(lengths[:, tid, None], self.eps)
            unit[lengths[:, tid] <= self.eps] = 0
            plane = np.column_stack((unit, -np.sum(unit * p[:, tid, 0], axis=1)))
            outer = np.einsum('fi,fj->fij', plane, plane)
            for v in self.tris[tid]:
                self.q[v] += outer
        self.homogeneous = np.concatenate((self.xyz, np.ones((*self.xyz.shape[:2], 1))), axis=2)
        # Texture penalty is accumulated as a second metric (in normalized UV).
        fields = HEADER.unpack(model.header)
        self.uv = self.st[:, 1:].astype(float) / np.array(fields[13:15])
        self.uv_sum = self.uv.copy()
        self.uv_sq = np.einsum('vi,vi->v', self.uv, self.uv)
        self.weight = np.ones(self.nv)
        diagonal = float(np.linalg.norm(np.ptp(self.xyz, axis=1), axis=1).max())
        self.uv_scale = self.UV_WEIGHT * max(diagonal * diagonal, 1.0) * len(self.xyz)
        self.uv_reference = self.uv_areas(self.tris, np.arange(len(self.tris)))
        edges = self.edges(range(len(self.tris)))
        for a, b in edges:
            if len(self.adj[a] & self.adj[b]) > 2:
                self.locked.update((a, b))
        for a, b in sorted(edges):
            self.push(a, b)

    def edges(self, tids):
        result = set()
        for tid in tids:
            if not self.alive[tid]:
                continue
            a, b, c = map(int, self.tris[tid])
            result.update((tuple(sorted((a, b))), tuple(sorted((b, c))), tuple(sorted((c, a)))))
        return result

    def neighbors(self, v):
        result = set()
        for tid in self.adj[v]:
            result.update(map(int, self.tris[tid]))
        result.discard(v)
        return result

    def uv_areas(self, triangles, tids):
        uv = self.st[triangles, 1:].astype(float)
        width = HEADER.unpack(self.model.header)[13]
        uv[..., 0] += ((self.front[tids, None] == 0) &
                        (self.st[triangles, 0] != 0)) * (width // 2)
        ab, ac = uv[:, 1] - uv[:, 0], uv[:, 2] - uv[:, 0]
        return ab[:, 0] * ac[:, 1] - ab[:, 1] * ac[:, 0]

    def push(self, a, b):
        if a in self.locked or b in self.locked:
            return
        # Hard seam-class constraint; UV differences within a chart get a
        # substantial accumulated penalty, not a blanket ban on simplification.
        if bool(self.st[a, 0]) != bool(self.st[b, 0]):
            return
        q = self.q[a] + self.q[b]
        w = self.weight[a] + self.weight[b]
        uvsum = self.uv_sum[a] + self.uv_sum[b]
        uvsq = self.uv_sq[a] + self.uv_sq[b]
        for keep, drop in ((a, b), (b, a)):
            point = self.homogeneous[:, keep]
            error = np.einsum('fi,fij,fj->', point, q, point)
            uv = self.uv[keep]
            uv_error = max(0.0, w * float(uv @ uv) - 2 * float(uv @ uvsum) + uvsq)
            cost = max(0.0, float(error)) + self.uv_scale * uv_error
            heapq.heappush(self.heap, (cost, keep, drop, int(self.version[keep]), int(self.version[drop])))

    def valid(self, keep, drop):
        shared = self.adj[keep] & self.adj[drop]
        if len(shared) not in (1, 2):
            return False
        kn, dn = self.neighbors(keep), self.neighbors(drop)
        opposite = set()
        for tid in shared:
            opposite.update(map(int, self.tris[tid]))
        opposite.difference_update((keep, drop))
        if kn & dn != opposite:       # manifold link condition
            return False
        kb = any(len(self.adj[keep] & self.adj[n]) == 1 for n in kn)
        db = any(len(self.adj[drop] & self.adj[n]) == 1 for n in dn)
        if (kb or db) and not (kb and db and len(shared) == 1):
            return False            # do not pull boundary into interior
        tids = sorted((self.adj[keep] | self.adj[drop]) - shared)
        if not tids:
            return False
        new = self.tris[tids].copy()
        new[new == drop] = keep
        if len({tuple(sorted(t)) for t in new}) != len(new):
            return False
        p = self.xyz[:, new]
        normals = np.cross(p[:, :, 1] - p[:, :, 0], p[:, :, 2] - p[:, :, 0])
        length = np.linalg.norm(normals, axis=2)
        # No new degeneracy in ANY pose. Already-collapsed source animation
        # poses are allowed, but frame 0 must always have a valid normal.
        if np.any((length <= self.eps) & (self.reference_areas[:, tids] > self.eps)):
            return False
        dot = np.einsum('ti,ti->t', normals[0], self.reference_normals[tids])
        if np.any(dot <= self.eps * self.eps):
            return False            # <=90 degrees from ORIGINAL frame-0 normal
        uv_area = self.uv_areas(new, np.array(tids))
        old_uv = self.uv_reference[tids]
        if np.any((old_uv != 0) & (uv_area * old_uv <= 0)):
            return False            # texture orientation/boundary preserved
        return True

    def collapse(self, keep, drop):
        affected = self.adj[keep] | self.adj[drop]
        touched = {int(v) for tid in affected for v in self.tris[tid]}
        for tid in list(affected):
            old = self.tris[tid].copy()
            for v in old:
                self.adj[v].discard(tid)
            new = np.where(old == drop, keep, old)
            if len(set(new)) < 3:
                self.alive[tid] = False
                self.count -= 1
            else:
                self.tris[tid] = new
                for v in new:
                    self.adj[v].add(tid)
        self.parent[drop] = keep
        self.q[keep] += self.q[drop]
        self.uv_sum[keep] += self.uv_sum[drop]
        self.uv_sq[keep] += self.uv_sq[drop]
        self.weight[keep] += self.weight[drop]
        self.collapses += 1
        local = set()
        for v in touched:
            self.version[v] += 1
            local.update(self.adj[v])
        for a, b in sorted(self.edges(local)):
            self.push(a, b)

    def run_to(self, ratio: float) -> tuple[Model, dict]:
        target = max(1, math.ceil(len(self.model.triangles) * ratio))
        while self.count > target and self.heap:
            _, keep, drop, kv, dv = heapq.heappop(self.heap)
            if (kv != self.version[keep] or dv != self.version[drop] or
                    not self.adj[keep] or not self.adj[drop]):
                continue
            if not self.valid(keep, drop):
                self.rejections += 1
                continue
            if self.count - len(self.adj[keep] & self.adj[drop]) < 1:
                continue
            self.collapse(keep, drop)
        return self.snapshot(ratio, target)

    def snapshot(self, ratio, target):
        tids = np.flatnonzero(self.alive)
        used = sorted(set(map(int, self.tris[tids].flat)))
        remap = {old: new for new, old in enumerate(used)}
        triangles = [(int(self.front[t]), *(remap[int(v)] for v in self.tris[t])) for t in tids]
        frames = []
        for frame in self.model.frames:
            poses = [Pose(p.metadata, b''.join(p.vertices[v * 4:v * 4 + 4] for v in used)) for p in frame.poses]
            frames.append(Frame(frame.prefix, poses))
        result = Model(self.model.header, self.model.skins, [self.model.stverts[v] for v in used],
                       triangles, frames, self.model.trailer)
        representatives = []
        for v in range(self.nv):
            root = v
            while self.parent[root] != root:
                root = int(self.parent[root])
            if root not in remap:     # unused input vertices / removed isolated faces
                delta = self.xyz[:, used] - self.xyz[:, v, None]
                root = used[int(np.argmin(np.mean(np.sum(delta * delta, axis=2), axis=0)))]
            representatives.append(root)
        deviation = np.linalg.norm(self.xyz - self.xyz[:, representatives], axis=2)
        report = dict(ratio=ratio, target_triangles=target, triangles=len(triangles), vertices=len(used),
                      source_triangles=len(self.model.triangles), source_vertices=self.nv,
                      poses=len(self.xyz), mean_deviation=float(deviation.mean()),
                      max_deviation=float(deviation.max()), reached_target=len(triangles) <= target,
                      collapses=self.collapses, rejected_candidates=self.rejections,
                      removed_input_degenerates=self.input_degenerates)
        return result, report


def assert_metadata(original: Model, lod: Model):
    """Check the serialization contract, including grouped skins and frames."""
    a, b = bytearray(original.to_bytes()[:84]), bytearray(lod.to_bytes()[:84])
    a[60:68] = b[60:68] = b'\0' * 8
    if a != b or original.skins != lod.skins or original.trailer != lod.trailer:
        raise AssertionError('header/skin/trailer metadata changed')
    if len(original.frames) != len(lod.frames):
        raise AssertionError('frame count changed')
    for f, g in zip(original.frames, lod.frames):
        if f.prefix != g.prefix or len(f.poses) != len(g.poses):
            raise AssertionError('frame group layout/intervals changed')
        if any(p.metadata != q.metadata for p, q in zip(f.poses, g.poses)):
            raise AssertionError('frame name/bounds changed')


def fixture(grouped: bool) -> bytes:
    """Small textured animated grid; deliberately includes nonzero metadata."""
    side = 5
    nv = side * side
    tri = []
    for y in range(side - 1):
        for x in range(side - 1):
            a = y * side + x
            tri.extend(((1, a, a + 1, a + side), (1, a + 1, a + side + 1, a + side)))
    header = HEADER.pack(b'IDPO', 6, 1., 1., 1., -10., -20., -30., 100., 1., 2., 3.,
                         1, 8, 8, nv, len(tri), 2, 1, 8, 11.)
    skin = I32.pack(0) + bytes(range(64))
    if grouped:
        skin = struct.pack('<ii2f', 1, 2, .1, .2) + bytes(range(64)) * 2
    st = [(0, x, y) for y in range(side) for x in range(side)]
    poses = []
    for frame in range(3):
        meta = bytes((0, 0, 0, 0, 255, 255, 255, 0)) + f'pose{frame}'.encode().ljust(16, b'\0')
        verts = b''.join(bytes((x * 10, y * 10, frame * (x + y), (x + y + frame) % 162))
                         for y in range(side) for x in range(side))
        poses.append(Pose(meta, verts))
    frames = [Frame(I32.pack(0), [poses[0]])]
    if grouped:
        prefix = struct.pack('<ii', 1, 2) + poses[0].metadata[:8] + struct.pack('<2f', .1, .3)
        frames.append(Frame(prefix, poses[1:]))
    else:
        frames.append(Frame(I32.pack(0), [poses[1]]))
    return Model(header, skin, st, tri, frames, b'roundtrip-tail').to_bytes()


def selftest(data: bytes | None = None):
    for raw in (fixture(False), fixture(True)):
        model = read_mdl(raw)
        assert model.to_bytes() == raw, 'synthetic roundtrip failed'
        builder = Simplifier(model)
        for ratio in (.5, .25):
            lod, _ = builder.run_to(ratio)
            parsed = read_mdl(lod.to_bytes())
            assert parsed.to_bytes() == lod.to_bytes()
            assert_metadata(model, parsed)
    if data is not None:
        assert read_mdl(data).to_bytes() == data, 'input roundtrip failed'
    print('SELFTEST PASS: single/group skins and frames, roundtrip, LOD metadata' +
          (', input byte equality' if data is not None else ''))


def build(data: bytes, name: str, out_dir: Path, ratios, report: bool, source: Path | None = None):
    model = read_mdl(data)
    if model.to_bytes() != data:
        raise AssertionError('input roundtrip failed')
    builder = Simplifier(model)
    out_dir.mkdir(parents=True, exist_ok=True)
    for level, ratio in enumerate(ratios, 1):
        lod, stats = builder.run_to(ratio)
        output = out_dir / f'{Path(name).stem}_lod{level}.mdl'
        if source is not None and output.resolve() == source.resolve():
            raise ValueError('refusing to overwrite source model')
        encoded = lod.to_bytes()
        checked = read_mdl(encoded)
        assert_metadata(model, checked)
        if checked.to_bytes() != encoded:
            raise AssertionError('output roundtrip failed')
        # A same-directory temporary file avoids leaving a partial MDL on errors.
        temporary = output.with_suffix('.mdl.tmp')
        try:
            temporary.write_bytes(encoded)
            temporary.replace(output)
        finally:
            temporary.unlink(missing_ok=True)
        status = 'target reached' if stats['reached_target'] else 'CONSTRAINED: target not reached'
        if report:
            print(f'{output.name}: tris {len(model.triangles)} -> {stats["triangles"]} '
                  f'(target {stats["target_triangles"]}), verts {len(model.stverts)} -> {stats["vertices"]}; '
                  f'mean {stats["mean_deviation"]:.6f}, max {stats["max_deviation"]:.6f} Quake units; '
                  f'{stats["poses"]} poses; {status}', flush=True)
        else:
            print(f'{output}: {status}', flush=True)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', nargs='?', type=Path)
    parser.add_argument('--ratios', nargs=2, type=float, default=(.5, .25), metavar=('LOD1', 'LOD2'))
    parser.add_argument('--out-dir', type=Path)
    parser.add_argument('--report', action='store_true', help='all-pose correspondence displacement in Quake units')
    parser.add_argument('--selftest', action='store_true', help='run roundtrip/metadata tests; do not write LOD files')
    parser.add_argument('--batch', type=Path, help='process direct .mdl children, skipping *_lod*.mdl')
    parser.add_argument('--from-pak', nargs=2, metavar=('PAK', 'MEMBER'))
    args = parser.parse_args(argv)
    if sum((args.input is not None, args.batch is not None, args.from_pak is not None)) > 1:
        parser.error('choose exactly one input mode')
    if not all(math.isfinite(r) and 0 < r <= 1 for r in args.ratios) or args.ratios[1] > args.ratios[0]:
        parser.error('ratios must satisfy 0 < LOD2 <= LOD1 <= 1')
    try:
        if args.from_pak:
            path, member = args.from_pak
            data = read_pak(Path(path), member)
            if args.selftest:
                selftest(data)
            else:
                build(data, PurePosixPath(member.replace('\\', '/')).name,
                      args.out_dir or Path('out/progs'), args.ratios, args.report)
        elif args.input:
            data = args.input.read_bytes()
            if args.selftest:
                selftest(data)
            else:
                build(data, args.input.name, args.out_dir or args.input.parent,
                      args.ratios, args.report, args.input)
        elif args.batch:
            if not args.batch.is_dir():
                raise ValueError(f'not a directory: {args.batch}')
            files = sorted(p for p in args.batch.iterdir() if p.is_file() and p.suffix.lower() == '.mdl'
                           and not re.search(r'_lod.*\.mdl$', p.name, re.IGNORECASE))
            if not files:
                raise ValueError('no source MDL files in batch directory')
            failures = 0
            for path in files:
                try:
                    data = path.read_bytes()
                    if args.selftest:
                        selftest(data)
                    else:
                        build(data, path.name, args.out_dir or args.batch, args.ratios, args.report, path)
                except (OSError, ValueError, AssertionError) as exc:
                    print(f'{path.name}: ERROR: {exc}', file=sys.stderr)
                    failures += 1
            return int(failures != 0)
        elif args.selftest:
            selftest()
        else:
            parser.error('provide an input, --from-pak, --batch or --selftest')
    except (OSError, ValueError, AssertionError) as exc:
        print(f'ERROR: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())

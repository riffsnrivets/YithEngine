#!/usr/bin/env python3
"""ZMESH v1 + PNG -> Quake IDPO v6, optional LODs and atomic installation.

Dependencies: NumPy, Pillow, sibling zmdl_lod.py and anorms.h.
GPL-2.0-or-later, Zero Engine project, 2026.
"""
from __future__ import annotations

import argparse
import json
import math
import os
from pathlib import Path
import re
import struct
import sys
import tempfile

import numpy as np
try:
    from PIL import Image          # optional: Blender's bundled Python has numpy but no Pillow
except ImportError:
    Image = None
import zlib

from zmdl_lod import Model, Frame, Pose, HEADER, I32, Simplifier, assert_metadata, read_mdl, read_pak

HERE = Path(__file__).resolve().parent
DEFAULT_PALETTE = Path(r'C:\Qtools\src\maps\generator\palette.lmp')
# The Quake palette is id Software's and is not in the repository: without --palette it
# comes from the user's own id1 folder (ZERO_ID1, default C:\Quake Zero\id1).
DEFAULT_ID1 = Path(os.environ.get('ZERO_ID1', r'C:\Quake Zero\id1'))
MF_HOLEY = 1 << 14
WEIGHTS = np.array((0.2126, 0.7152, 0.0722), dtype=np.float64)


def user_palette() -> tuple[bytes, Path]:
    """Palette bytes and their source, from DEFAULT_PALETTE or the user's id1."""
    for loose in (DEFAULT_PALETTE, DEFAULT_ID1 / 'gfx' / 'palette.lmp'):
        if loose.is_file():
            return loose.read_bytes(), loose
    for name in ('pak0.pak', 'PAK0.PAK'):
        pak = DEFAULT_ID1 / name
        if pak.is_file():
            return read_pak(pak, 'gfx/palette.lmp'), pak
    raise FileNotFoundError('no Quake palette: pass --palette, or set ZERO_ID1 to your id1 folder')


def load_palette(path: Path | None = None) -> np.ndarray:
    if path:
        raw = path.read_bytes()
    else:
        raw, path = user_palette()
    if len(raw) != 768:
        raise ValueError(f'{path}: palette must contain exactly 768 bytes')
    return np.frombuffer(raw, np.uint8).reshape(256, 3).copy()


def load_normals() -> np.ndarray:
    text = (HERE / 'anorms.h').read_text(encoding='ascii')
    rows = re.findall(r'\{\s*([-\d.]+),\s*([-\d.]+),\s*([-\d.]+)\s*\}', text)
    table = np.array(rows, dtype=np.float64)
    if table.shape != (162, 3):
        raise ValueError('anorms.h must contain the 162 Quake normals, in original order')
    return table / np.linalg.norm(table, axis=1)[:, None]


def integer(value, label, low, high):
    if type(value) is not int or not low <= value <= high:
        raise ValueError(f'{label}: expected integer in [{low}, {high}]')
    return value


def vectors(value, columns, label):
    if not isinstance(value, list) or not value:
        raise ValueError(f'{label}: expected nonempty array')
    if any(not isinstance(row, list) or len(row) != columns or
           any(type(x) not in (int, float) for x in row) for row in value):
        raise ValueError(f'{label}: expected numeric vectors of length {columns}')
    a = np.array(value, dtype=np.float64)
    if not np.isfinite(a).all():
        raise ValueError(f'{label}: positions/UV must be finite')
    return a


def frame_name(value):
    if not isinstance(value, str) or not value or '\0' in value:
        raise ValueError('frame name must be a nonempty string without NUL')
    try:
        encoded = value.encode('ascii')
    except UnicodeEncodeError as exc:
        raise ValueError('MDL frame names must be ASCII') from exc
    if len(encoded) > 16:
        raise ValueError(f'frame name {value!r} exceeds MDL 16-byte limit')
    return encoded.ljust(16, b'\0')


def validate(document):
    if not isinstance(document, dict) or document.get('format') != 'zmesh' or document.get('version') != 1:
        raise ValueError('expected zmesh format version 1')
    name = document.get('name')
    if not isinstance(name, str) or not re.fullmatch(r'[A-Za-z0-9_-][A-Za-z0-9_.-]*', name):
        raise ValueError('name must be a simple ASCII model name, without path separators')
    flags = integer(document.get('flags', 0), 'flags', 0, 0x7fffffff)
    synctype = integer(document.get('synctype', 0), 'synctype', 0, 1)
    uv = vectors(document.get('uv'), 2, 'uv')
    if np.any((uv < 0) | (uv > 1)):
        raise ValueError('ZMESH v1 UV coordinates must lie in [0,1], v=0 at top')
    frames = document.get('frames')
    if not isinstance(frames, list) or not 1 <= len(frames) <= 1024:
        raise ValueError('expected 1..1024 animation poses (Zero Engine limit)')
    positions, names = [], []
    for f in frames:
        if not isinstance(f, dict):
            raise ValueError('each frame must be an object')
        positions.append(vectors(f.get('positions'), 3, 'frame.positions'))
        names.append(frame_name(f.get('name')))
    if len({p.shape for p in positions}) != 1:
        raise ValueError('all frames must have the same position count')
    positions = np.array(positions)
    triangles = document.get('triangles')
    if not isinstance(triangles, list) or not 1 <= len(triangles) <= 4096:
        raise ValueError('expected 1..4096 triangles (Zero Engine limit)')
    for tri in triangles:
        if not isinstance(tri, list) or len(tri) != 3:
            raise ValueError('each triangle needs three [position, UV] corners')
        for pair in tri:
            if not isinstance(pair, list) or len(pair) != 2:
                raise ValueError('each corner must be [position index, UV index]')
            integer(pair[0], 'position index', 0, positions.shape[1] - 1)
            integer(pair[1], 'UV index', 0, len(uv) - 1)
        if len({p[0] for p in tri}) != 3:
            raise ValueError('triangle repeats a position index')
    triangles = np.array(triangles, dtype=np.int64)
    groups = document.get('groups', [])
    if not isinstance(groups, list):
        raise ValueError('groups must be an array')
    owner = {}
    for gi, group in enumerate(groups):
        if not isinstance(group, dict) or not isinstance(group.get('name'), str):
            raise ValueError('each group needs a name and frames array')
        indices = group.get('frames')
        if not isinstance(indices, list) or not indices:
            raise ValueError('group.frames must be nonempty')
        for index in indices:
            integer(index, 'group frame index', 0, len(frames) - 1)
            if index in owner:
                raise ValueError('a frame may appear in only one group, once')
            owner[index] = gi
        interval = group.get('interval')
        if type(interval) not in (int, float) or not math.isfinite(interval) or interval <= 0:
            raise ValueError('group.interval must be finite and positive')
        with np.errstate(over='ignore', under='ignore'):
            times = (np.arange(1, len(indices) + 1) * interval).astype(np.float32)
        if not np.isfinite(times).all() or times[0] <= 0 or np.any(np.diff(times) <= 0):
            raise ValueError('group cumulative intervals cannot be represented as float32')
    # A group is emitted at its first referenced source index; internal order
    # is group.frames order. Ungrouped frames stay in source order.
    layout = []
    emitted = set()
    for index in range(len(frames)):
        if index not in owner:
            layout.append(([index], None))
        elif owner[index] not in emitted:
            group = groups[owner[index]]
            layout.append((group['frames'], float(group['interval'])))
            emitted.add(owner[index])
    return name, flags, synctype, uv, positions, names, triangles, layout


def png_path(base: Path, value):
    if not isinstance(value, str) or not value:
        raise ValueError('skin paths must be nonempty strings relative to the JSON')
    p = Path(value)
    if p.is_absolute() or p.drive:
        raise ValueError('skin paths must be relative to the JSON')
    return base / p


def read_skins(document, base):
    extra = document.get('extra_skins', [])
    if not isinstance(extra, list):
        raise ValueError('extra_skins must be an array')
    paths = [png_path(base, p) for p in [document.get('skin'), *extra]]
    if len(paths) > 32:
        raise ValueError('MDL supports at most 32 skins')
    skins = []
    for path in paths:
        if Image is None:
            rgba = _read_png_rgba(path)
            if rgba.shape[0] > 480 or rgba.shape[1] > 4096:
                raise ValueError(f'{path}: maximum skin size is 4096x480 (height is engine limit)')
            skins.append(rgba)
            continue
        with Image.open(path) as im:
            if im.format != 'PNG' or im.mode not in ('RGB', 'RGBA'):
                raise ValueError(f'{path}: expected RGB or RGBA PNG')
            if im.height > 480 or im.width > 4096:
                raise ValueError(f'{path}: maximum skin size is 4096x480 (height is engine limit)')
            skins.append(np.array(im.convert('RGBA')))
    if len({s.shape for s in skins}) != 1:
        raise ValueError('all skins must have identical dimensions')
    return skins



def _read_png_rgba(path):
    """Minimal PNG reader (Claude): 8-bit gray/RGB/RGBA/palette, non-interlaced.
    Lets the builder run inside Blender's own Python, where Pillow is missing."""
    data = Path(path).read_bytes()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError(f'{path}: not a PNG')
    pos, idat, plte, trns = 8, [], None, None
    width = height = depth = ctype = interlace = None
    while pos < len(data):
        length, kind = struct.unpack('>I4s', data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b'IHDR':
            width, height, depth, ctype, _, _, interlace = struct.unpack('>IIBBBBB', chunk)
        elif kind == b'PLTE':
            plte = np.frombuffer(chunk, np.uint8).reshape(-1, 3)
        elif kind == b'tRNS':
            trns = np.frombuffer(chunk, np.uint8)
        elif kind == b'IDAT':
            idat.append(chunk)
        elif kind == b'IEND':
            break
    if depth != 8 or interlace:
        raise ValueError(f'{path}: only 8-bit non-interlaced PNG is supported without Pillow')
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    raw = zlib.decompress(b''.join(idat))
    stride = width * channels
    out = np.zeros((height, stride), np.uint8)
    prev = np.zeros(stride, np.int32)
    for y in range(height):
        f = raw[y * (stride + 1)]
        line = np.frombuffer(raw, np.uint8, stride, y * (stride + 1) + 1).astype(np.int32)
        if f == 0:
            cur = line
        elif f == 2:
            cur = (line + prev) & 255
        else:
            cur = np.zeros(stride, np.int32)
            for x in range(stride):
                a = cur[x - channels] if x >= channels else 0
                b = prev[x]
                c = prev[x - channels] if x >= channels else 0
                if f == 1:
                    pred = a
                elif f == 3:
                    pred = (a + b) >> 1
                else:
                    pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                    pred = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                cur[x] = (line[x] + pred) & 255
        out[y] = cur
        prev = cur
    px = out.reshape(height, width, channels)
    if ctype == 3:
        rgb = plte[px[:, :, 0]]
        alpha = np.full((height, width), 255, np.uint8)
        if trns is not None:
            table = np.full(256, 255, np.uint8); table[:len(trns)] = trns
            alpha = table[px[:, :, 0]]
        return np.dstack([rgb, alpha])
    if ctype == 0:
        px = np.repeat(px, 3, axis=2)
    elif ctype == 4:
        px = np.dstack([np.repeat(px[:, :, :1], 3, axis=2), px[:, :, 1:]])
    if px.shape[2] == 3:
        px = np.dstack([px, np.full((height, width), 255, np.uint8)])
    return px


def quantize_skin(rgba, palette, dither=False, alpha_fullbright=False):
    """Weighted RGB distance; original pixels, not dither error, gate emission.

    Alpha <128 is cutout. With explicit --alpha-fullbright, alpha 128..254
    marks emissive pixels; 255 remains ordinary opaque. Otherwise partial
    alpha >=128 is opaque. Very bright original RGB (luma >=240) may also
    choose 224..254. Index 255 is reserved for transparent texels.
    """
    rgb = rgba[..., :3].astype(np.float64)
    transparent = rgba[..., 3] < 128
    marked = (rgba[..., 3] >= 128) & (rgba[..., 3] < 255) & alpha_fullbright
    bright = rgb @ WEIGHTS >= 240.0
    category = np.where(marked, 2, np.where(bright, 1, 0))
    choices = (np.arange(224), np.arange(255), np.arange(224, 255))
    pal = palette.astype(np.float64)
    result = np.full(rgba.shape[:2], 255, dtype=np.uint8)
    if not dither:
        for kind, indices in enumerate(choices):
            mask = (category == kind) & ~transparent
            colors, inverse = np.unique(rgba[..., :3][mask], axis=0, return_inverse=True)
            nearest = []
            for start in range(0, len(colors), 1024):
                delta = colors[start:start+1024, None].astype(float) - pal[indices]
                nearest.extend(indices[np.argmin(np.sum(delta * delta * WEIGHTS, axis=2), axis=1)])
            if len(colors):
                result[mask] = np.asarray(nearest, np.uint8)[inverse]
    else:
        work = rgb.copy()
        height, width = result.shape
        for y in range(height):
            for x in range(width):
                if transparent[y, x]:
                    continue
                indices = choices[category[y, x]]
                color = np.clip(work[y, x], 0, 255)
                delta = pal[indices] - color
                index = indices[int(np.argmin(np.sum(delta * delta * WEIGHTS, axis=1)))]
                result[y, x] = index
                error = color - pal[index]
                for dx, dy, fraction in ((1, 0, 7/16), (-1, 1, 3/16), (0, 1, 5/16), (1, 1, 1/16)):
                    nx, ny = x + dx, y + dy
                    if 0 <= nx < width and ny < height and not transparent[ny, nx]:
                        work[ny, nx] += error * fraction
    # Pad on the right with the edge texel; do not stretch/reinterpret source UVs.
    pad = (-result.shape[1]) % 4
    if pad:
        result = np.pad(result, ((0, 0), (0, pad)), mode='edge')
    return result, bool(transparent.any())


def make_model(document, base: Path, palette, dither=False, alpha_fullbright=False):
    name, flags, synctype, uv, xyz, names, corners, layout = validate(document)
    rgba = read_skins(document, base)
    height, width = rgba[0].shape[:2]
    skin_bytes = []
    skin_report = []
    for skin in rgba:
        pixels, cutout = quantize_skin(skin, palette, dither, alpha_fullbright)
        if cutout:
            flags |= MF_HOLEY
        skin_bytes.append(I32.pack(0) + pixels.tobytes())
        skin_report.append(dict(fullbright_texels=int(((pixels >= 224) & (pixels < 255)).sum()),
                                transparent_texels=int((pixels == 255).sum())))
    padded_width = (width + 3) & ~3
    # Engine samples (s+.5)/skinwidth, (t+.5)/skinheight. Round to nearest
    # texel center on the ORIGINAL image, then retain those texels when padding.
    st = np.minimum(np.floor(uv * (width, height)).astype(np.int64), (width - 1, height - 1))
    mapping, source_indices, stverts, triangles = {}, [], [], []
    for tri in corners:
        indices = []
        for p, t in tri:
            key = (int(p), int(st[t, 0]), int(st[t, 1]))
            if key not in mapping:
                mapping[key] = len(stverts)
                source_indices.append(int(p))
                stverts.append((0, key[1], key[2]))
            indices.append(mapping[key])
        # ZMESH is CCW; Quake MDL uses CW (engine glFrontFace(GL_CW)).
        # facesfront controls the half-skin seam offset, NOT geometric winding.
        triangles.append((1, indices[0], indices[2], indices[1]))
    if len(stverts) > 2400:
        raise ValueError(f'{len(stverts)} vertices after UV splitting exceeds engine limit 2400')
    low = xyz.min(axis=(0, 1))
    high = xyz.max(axis=(0, 1))
    with np.errstate(over='ignore', under='ignore'):
        origin = low.astype(np.float32).astype(np.float64)
        scale = np.where(high > low, (high - low) / 255., 1.).astype(np.float32).astype(np.float64)
    if not np.isfinite(origin).all() or not np.isfinite(scale).all() or np.any(scale <= 0):
        raise ValueError('positions cannot be represented by finite MDL float32 scale/origin')
    packed_xyz = np.clip(np.floor((xyz - origin) / scale + .5), 0, 255).astype(np.uint8)
    decoded = packed_xyz.astype(float) * scale + origin
    table = load_normals()
    all_poses = []
    degenerate_counts = []
    source_triangles = corners[..., 0]
    for fi, positions in enumerate(xyz):
        points = positions[source_triangles]
        face_normals = np.cross(points[:, 1] - points[:, 0], points[:, 2] - points[:, 0])
        degenerate_counts.append(int((np.linalg.norm(face_normals, axis=1) <= 1e-12).sum()))
        normals = np.zeros_like(positions)
        for corner in range(3):
            np.add.at(normals, source_triangles[:, corner], face_normals)
        length = np.linalg.norm(normals, axis=1)
        normals[length <= 1e-12] = (0, 0, 1)
        length[length <= 1e-12] = 1
        normal_indices = np.argmax((normals / length[:, None]) @ table.T, axis=1).astype(np.uint8)
        packed = np.column_stack((packed_xyz[fi, source_indices], normal_indices[source_indices]))
        bmin = bytes(packed[:, :3].min(axis=0)) + b'\0'
        bmax = bytes(packed[:, :3].max(axis=0)) + b'\0'
        all_poses.append(Pose(bmin + bmax + names[fi], packed.tobytes()))
    frames = []
    pose_order = []
    for indices, interval in layout:
        pose_order.extend(indices)
        if interval is None:
            prefix = I32.pack(0)
        else:
            bounds = packed_xyz[indices][:, source_indices]
            bmin = bytes(bounds.min(axis=(0, 1))) + b'\0'
            bmax = bytes(bounds.max(axis=(0, 1))) + b'\0'
            times = np.arange(1, len(indices) + 1, dtype=np.float64) * interval
            prefix = struct.pack('<ii', 1, len(indices)) + bmin + bmax + times.astype('<f4').tobytes()
        frames.append(Frame(prefix, [all_poses[i] for i in indices]))
    radius = float(np.linalg.norm(decoded[:, source_indices], axis=2).max())
    stored_radius = np.float32(radius)
    if stored_radius < radius:
        stored_radius = np.nextafter(stored_radius, np.float32(np.inf))
    if not math.isfinite(stored_radius):
        raise ValueError('boundingradius exceeds float32 range')
    # ZMESH v1 has no eye position; zero is an explicit, stable default.
    p = decoded[0, source_triangles]
    area = np.linalg.norm(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]), axis=1) * .5
    mdl_size = float(np.mean(area))
    if mdl_size > np.finfo(np.float32).max:
        raise ValueError('model area exceeds float32 range')
    header = HEADER.pack(b'IDPO', 6, *scale, *origin, stored_radius, 0., 0., 0.,
                         len(rgba), padded_width, height, len(stverts), len(triangles), len(frames),
                         synctype, flags, mdl_size)
    model = Model(header, b''.join(skin_bytes), stverts, triangles, frames)
    # The shared reader catches any writer/MDL-layout disagreement before IO.
    encoded = model.to_bytes()
    if read_mdl(encoded).to_bytes() != encoded:
        raise ValueError('internal MDL roundtrip mismatch')
    errors = np.linalg.norm(xyz - decoded, axis=2)
    report = dict(name=name, source_positions=xyz.shape[1], vertices=len(stverts),
                  triangles=len(triangles), frames=len(frames), poses=len(all_poses), pose_order=pose_order,
                  skin_original=[width, height], skin_mdl=[padded_width, height], skins=skin_report,
                  flags=flags, mean_error_per_pose=errors.mean(axis=1).tolist(),
                  max_error=float(errors.max()), degenerate_triangles_per_pose=degenerate_counts,
                  eyeposition=[0, 0, 0])
    return model, report


def atomic_write(path: Path, payload: bytes, backup=False):
    """Atomic per-file replacement. Backup preserves the previous bytes.

    A model plus its LODs is NOT a filesystem-wide transaction; run installation
    while the game is stopped. No input game executable is launched here.
    """
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(prefix='.' + path.name + '.', suffix='.tmp',
                                         dir=path.parent, delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
        if backup and path.exists():
            atomic_write(path.with_name(path.name + '.bak'), path.read_bytes())
        os.replace(temporary, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def build_file(source: Path, out: Path | None = None, lod=False, install: Path | None = None,
               palette_path: Path | None = None, dither=False, alpha_fullbright=False):
    document = json.loads(source.read_text(encoding='utf-8-sig'))
    palette = load_palette(palette_path)
    model, report = make_model(document, source.parent, palette, dither, alpha_fullbright)
    out = out or source.parent / (document['name'] + '.mdl')
    if out.suffix.lower() != '.mdl':
        raise ValueError('--out must have .mdl extension')
    payloads = {out.name: model.to_bytes()}
    report['lods'] = []
    # Finish generation and validate EVERYTHING before publishing any output.
    if lod:
        builder = Simplifier(model)
        for level, ratio in enumerate((.5, .25), 1):
            reduced, stats = builder.run_to(ratio)
            encoded = reduced.to_bytes()
            assert_metadata(model, read_mdl(encoded))
            payloads[f'{out.stem}_lod{level}.mdl'] = encoded
            report['lods'].append(stats)
    jobs = {}
    for filename, data in payloads.items():
        jobs[(out.parent / filename).resolve()] = (data, False)
    if install is not None:
        for filename, data in payloads.items():
            # Merge identical output/install destinations BEFORE writing, so
            # the .bak cannot accidentally contain the newly generated model.
            jobs[(install / 'progs' / filename).resolve()] = (data, True)
    for path, (data, backup) in jobs.items():
        atomic_write(path, data, backup)
    report['outputs'] = [str(p) for p in jobs]
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('--out', type=Path)
    parser.add_argument('--lod', action='store_true')
    parser.add_argument('--install', type=Path)
    parser.add_argument('--report', action='store_true')
    parser.add_argument('--palette', type=Path)
    parser.add_argument('--dither', action='store_true')
    parser.add_argument('--alpha-fullbright', action='store_true',
                        help='explicit emission mask: alpha 128..254; alpha <128 is cutout')
    args = parser.parse_args(argv)
    try:
        report = build_file(args.input, args.out, args.lod, args.install, args.palette,
                            args.dither, args.alpha_fullbright)
    except (OSError, ValueError, KeyError, struct.error, AssertionError) as exc:
        print(f'ERROR: {exc}', file=sys.stderr)
        return 1
    if args.report:
        print(json.dumps(report, indent=2, ensure_ascii=False))
    else:
        print('\n'.join(report['outputs']))
    return 0


if __name__ == '__main__':
    sys.exit(main())

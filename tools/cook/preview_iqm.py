#!/usr/bin/env python3
"""Bind-pose preview of an IQM model: flat-shaded orthographic front + side view as a PNG.

Pure Python (software z-buffer rasteriser and PNG writer, standard library only), so a human
can compare a cooked model with its source without starting the engine.

Usage:
  python preview_iqm.py IN.iqm OUT.png [--size 384x512] [--wire]

Quake axes: +X forward, +Z up. Left half looks at the model's front, right half at its side.
Every mesh gets its own tint (bodygroup alternatives are all drawn).
GPL-2.0-or-later, Zero Engine project, 2026.
"""
from __future__ import annotations

import argparse
import math
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import zcook_iqm as zc  # noqa: E402

BACKGROUND = (38, 40, 46)
TINTS = ((196, 200, 208), (224, 186, 150), (150, 190, 224), (170, 216, 160), (220, 170, 210), (226, 214, 150))
LIGHT = (-0.35, 0.45, 0.82)     # view space: x right, y up, z towards the viewer


def write_png(path, width, height, rgb):
    """rgb: bytes of width * height * 3, top row first."""
    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)

    raw = b''.join(b'\x00' + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


# view = (right axis, up axis, towards-viewer axis) as (index, sign) in model space
VIEWS = (((1, 1.0), (2, 1.0), (0, 1.0)),      # front: camera on +X looking back at the model
         ((0, 1.0), (2, 1.0), (1, -1.0)))     # side: camera on -Y, model faces right


def render(model, width=384, height=512, wire=False):
    """Returns (image width, image height, rgb bytes) with both views side by side."""
    pos = model.array(zc.IQM_POSITION)
    lo = [min(p[k] for p in pos) for k in range(3)]
    hi = [max(p[k] for p in pos) for k in range(3)]
    mid = [(lo[k] + hi[k]) * 0.5 for k in range(3)]
    scale = min((height - 24) / max(hi[2] - lo[2], 1e-6), (width - 24) / max(hi[0] - lo[0], hi[1] - lo[1], 1e-6))
    mesh_of = [0] * len(model.tris)
    for i, mesh in enumerate(model.meshes):
        for t in range(mesh['first_triangle'], mesh['first_triangle'] + mesh['num_triangles']):
            mesh_of[t] = i
    norm = math.sqrt(sum(c * c for c in LIGHT))
    light = tuple(c / norm for c in LIGHT)
    total_w = width * 2
    pixels = bytearray(bytes(BACKGROUND) * (total_w * height))
    for view_index, ((ax, sx), (ay, sy), (az, sz)) in enumerate(VIEWS):
        zbuf = [-1e30] * (width * height)
        x0 = view_index * width
        pts = [((p[ax] - mid[ax]) * sx * scale + width * 0.5, height * 0.5 - (p[ay] - mid[ay]) * sy * scale,
                (p[az] - mid[az]) * sz * scale) for p in pos]
        for t, (ia, ib, ic) in enumerate(model.tris):
            a, b, c = pts[ia], pts[ib], pts[ic]
            ux, uy, uz = b[0] - a[0], a[1] - b[1], b[2] - a[2]      # y flipped back to "up"
            vx, vy, vz = c[0] - a[0], a[1] - c[1], c[2] - a[2]
            nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
            length = math.sqrt(nx * nx + ny * ny + nz * nz)
            area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
            if length < 1e-12 or abs(area) < 1e-9:
                continue
            if nz < 0:      # two-sided: files may be wound either way
                nx, ny, nz = -nx, -ny, -nz
            shade = 0.22 + 0.78 * max(0.0, (nx * light[0] + ny * light[1] + nz * light[2]) / length)
            tint = TINTS[mesh_of[t] % len(TINTS)]
            colour = bytes(min(255, int(ch * shade + 0.5)) for ch in tint)
            edge = bytes(int(ch * 0.35) for ch in colour)
            min_x = max(0, int(math.floor(min(a[0], b[0], c[0]))))
            max_x = min(width - 1, int(math.ceil(max(a[0], b[0], c[0]))))
            min_y = max(0, int(math.floor(min(a[1], b[1], c[1]))))
            max_y = min(height - 1, int(math.ceil(max(a[1], b[1], c[1]))))
            inv = 1.0 / area
            for y in range(min_y, max_y + 1):
                py = y + 0.5
                for x in range(min_x, max_x + 1):
                    px = x + 0.5
                    w0 = ((b[0] - px) * (c[1] - py) - (b[1] - py) * (c[0] - px)) * inv
                    w1 = ((c[0] - px) * (a[1] - py) - (c[1] - py) * (a[0] - px)) * inv
                    w2 = 1.0 - w0 - w1
                    if w0 < 0 or w1 < 0 or w2 < 0:
                        continue
                    depth = w0 * a[2] + w1 * b[2] + w2 * c[2]
                    if depth > zbuf[y * width + x]:
                        zbuf[y * width + x] = depth
                        o = (y * total_w + x0 + x) * 3
                        pixels[o:o + 3] = edge if wire and min(w0, w1, w2) < 0.035 else colour
    return total_w, height, bytes(pixels)


def main(argv=None):
    ap = argparse.ArgumentParser(description='Render the bind pose of an IQM as a flat-shaded front + side view PNG.')
    ap.add_argument('input', help='.iqm file')
    ap.add_argument('output', help='.png file to write')
    ap.add_argument('--size', default='384x512', help='size of one view, WxH (default 384x512)')
    ap.add_argument('--wire', action='store_true', help='darken triangle edges')
    args = ap.parse_args(argv)
    try:
        width, height = (int(x) for x in args.size.lower().split('x'))
        if not (16 <= width <= 4096 and 16 <= height <= 4096):
            raise ValueError
    except ValueError:
        ap.error('--size must look like 384x512')
    try:
        with open(args.input, 'rb') as f:
            model = zc.read_iqm(f.read())
    except (zc.CookError, OSError) as exc:
        print('preview_iqm: error: %s' % exc, file=sys.stderr)
        return 2
    w, h, rgb = render(model, width, height, args.wire)
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    write_png(args.output, w, h, rgb)
    print('%s: %d triangles, %d vertices, %d bones -> %s (%dx%d)' % (
        os.path.basename(args.input), len(model.tris), model.num_vertices, len(model.joints), args.output, w, h))
    return 0


if __name__ == '__main__':
    sys.exit(main())

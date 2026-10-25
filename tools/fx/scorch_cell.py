#!/usr/bin/env python3
"""Rewrites cell 2 (explosion scorch) of zero_decals.png. No dependencies.

The engine draws scorch marks with a darkening blend: wall *= 1 - alpha. Alpha is
soot density, not coverage, so the wall texture stays visible under the mark. A
fully opaque black disc (the old cell) reads as a hole in the wall.

Art: 16x16 pixels per cell scaled 4x (1 art pixel transparent border), soot
density quantised to a few levels so it matches the pixel-art style. The same
formula is generated in Quake/r_decal.c when no external texture is present.

    py -3 scorch_cell.py [zero_decals.png]
"""
import math
import os
import struct
import sys
import zlib

LEVELS = (0.0, 0.18, 0.38, 0.58, 0.76, 0.88)


def noise(x, y, seed):
    h = (x * 1973 + y * 9277 + seed * 26699) & 0xffffffff
    h = ((h ^ (h >> 7)) * 15731) & 0xffffffff
    h ^= h >> 13
    h = (h * 1376312589) & 0xffffffff
    return (h >> 8) & 255


def density(ax, ay):
    """Soot density 0..0.9 of art pixel (ax, ay), 0..15 with a 1-pixel empty border."""
    if ax < 1 or ax > 14 or ay < 1 or ay > 14:
        return 0.0
    dx, dy = ax - 7.5, ay - 7.5
    r = math.hypot(dx, dy) / 6.5
    ang = math.atan2(dy, dx)
    n = noise(ax, ay, 9) / 255.0
    rays = 0.5 + 0.5 * math.sin(ang * 7 + 1.1) * 0.8 + 0.2 * math.sin(ang * 3 - 0.6)
    reach = 0.72 + 0.30 * rays + 0.08 * n
    if r >= reach:
        return 0.0
    d = 0.90 * (1.0 - (r / reach) ** 1.15) * (0.88 + 0.12 * n) + 0.06
    return min(LEVELS, key=lambda level: abs(level - d))


def read_png(path):
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    pos, idat, w = 8, b"", 0
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", chunk)
            assert depth == 8 and ctype == 6 and not interlace, "expected 8-bit RGBA, not interlaced"
        elif kind == b"IDAT":
            idat += chunk
        pos += 12 + length
    raw, stride, rows, prev = zlib.decompress(idat), w * 4, [], bytearray(w * 4)
    for y in range(h):
        f, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - 4] if i >= 4 else 0
            b = prev[i]
            c = prev[i - 4] if i >= 4 else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(line)
        prev = line
    return w, h, rows


def write_png(path, w, h, rows):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)
    raw = b"".join(b"\0" + bytes(row) for row in rows)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def patch(path):
    w, h, rows = read_png(path)
    assert (w, h) == (256, 64), f"expected 256x64, got {w}x{h}"
    for y in range(64):
        for x in range(64):
            d = density(x // 4, y // 4)
            i = (128 + x) * 4
            rows[y][i:i + 4] = bytes((24, 18, 12, round(d * 255)))
    write_png(path, w, h, rows)
    return sum(1 for y in range(16) for x in range(16) if density(x, y) > 0)


if __name__ == "__main__":
    target = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "zero_decals.png")
    print(f"{target}: scorch cell rewritten, {patch(target)} soot pixels")

#!/usr/bin/env python3
"""Regenerate the six zt textures of zero_test1.wad; every other lump is kept as it is.

    py -3 gen_textures.py [--palette palette.lmp]

All textures in the wad are our own, drawn by code. These six replaced the id Software textures
the map used first (same sizes, so nothing had to be re-aligned):

    zt_tech  zt_door  zt_plat_top  zt_plat_side  *water_zt  *slime_zt

The palette comes from the user's own id1 (see tools/zero_pipeline/zmdl_build.py); only colour
indexes are written.
"""
import argparse
from pathlib import Path
import struct
import sys

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1]))
sys.path.insert(0, str(HERE.parents[1] / 'zero_pipeline'))
from zmdl_build import load_palette  # noqa: E402

WAD = HERE / 'zero_test1.wad'


def noise(w, h, top, seed):
    """Tileable noise in [0, 1]: waves with whole periods across the texture."""
    r = np.random.default_rng(seed)
    y, x = np.mgrid[0:h, 0:w]
    out = np.zeros((h, w))
    for fy in range(-top, top + 1):
        for fx in range(0, top + 1):
            if fx or fy:
                out += np.cos(2 * np.pi * (fx * x / w + fy * y / h + r.random())) / np.hypot(fx, fy) ** 1.3
    return (out - out.min()) / (out.max() - out.min())


def metal(w, h, colour, seed):
    grain = np.random.default_rng(seed + 1).random((h, w))
    return np.array(colour)[None, None] * (.75 + .3 * noise(w, h, 5, seed) + .1 * grain)[..., None]


def bevel(img, x0, y0, x1, y1, depth=.35):
    """Raised plate: lit top and left edges, dark bottom and right ones."""
    img[y0, x0:x1] *= 1 + depth
    img[y0:y1, x0] *= 1 + depth
    img[y1 - 1, x0:x1] *= 1 - depth
    img[y0:y1, x1 - 1] *= 1 - depth


def rivet(img, x, y):
    img[y, x] *= 1.6
    img[y + 1, x + 1] *= .45


def tech():
    img = metal(64, 64, (92, 88, 80), 11)
    for x0, y0, x1, y1 in ((0, 0, 40, 40), (40, 0, 64, 24), (40, 24, 64, 64), (0, 40, 40, 64)):
        bevel(img, x0, y0, x1, y1)
        for x, y in ((x0 + 3, y0 + 3), (x1 - 5, y0 + 3), (x0 + 3, y1 - 5), (x1 - 5, y1 - 5)):
            rivet(img, x, y)
    for y in range(32, 56, 4):                  # vent slots
        img[y:y + 2, 46:58] *= .35
    img[18:22, 8:32] *= np.array((1.25, .95, .6))  # worn paint stripe
    return img


def door():
    img = metal(16, 128, (110, 104, 92), 21)
    y, x = np.mgrid[0:128, 0:16]
    band = (y >= 96) & (y < 112)
    stripe = ((x + y) // 4) % 2 == 0
    img[band & stripe] = (170, 130, 40)
    img[band & ~stripe] = (34, 32, 30)
    for y0, y1 in ((0, 48), (48, 96), (96, 112), (112, 128)):
        bevel(img, 0, y0, 16, y1)
    return img


def plat_top():
    img = metal(64, 64, (104, 100, 94), 31)
    for cy in range(4, 64, 8):                  # tread plate
        for cx in range(4, 64, 8):
            s = 1 if (cx // 8 + cy // 8) % 2 else -1
            for k in range(-2, 3):
                img[cy + s * k, cx + k] *= 1.45
                img[cy + s * k + 1, cx + k] *= .6
    bevel(img, 0, 0, 64, 64)
    return img


def plat_side():
    img = metal(64, 16, (98, 92, 84), 41)
    bevel(img, 0, 0, 64, 16)
    img[7:9] *= .5
    for x in range(6, 64, 16):
        rivet(img, x, 3)
        rivet(img, x, 11)
    return img


def liquid(dark, light, seed):
    n = 1 - np.abs(2 * noise(64, 64, 6, seed) - 1)  # bright ridges
    return np.array(dark) + (np.array(light) - np.array(dark)) * (n ** 3)[..., None]


TEXTURES = {
    'zt_tech': tech, 'zt_door': door, 'zt_plat_top': plat_top, 'zt_plat_side': plat_side,
    '*water_zt': lambda: liquid((20, 32, 48), (84, 112, 130), 51),
    '*slime_zt': lambda: liquid((24, 36, 10), (110, 130, 40), 61),
}


def miptex(name, img, palette):
    h, w = img.shape[:2]
    levels = []
    for step in (1, 2, 4, 8):
        small = img.clip(0, 255).reshape(h // step, step, w // step, step, 3).mean((1, 3))
        # 224..255 glow in the dark: never used here
        levels.append(((small[:, :, None] - palette[None, None, :224].astype(float)) ** 2).sum(-1).argmin(-1)
                      .astype(np.uint8).tobytes())
    offsets = [40 + sum(map(len, levels[:i])) for i in range(4)]
    return struct.pack('<16sII4I', name.encode(), w, h, *offsets) + b''.join(levels)


def read_wad(data):
    count, table = struct.unpack('<ii', data[4:12])
    lumps = {}
    for i in range(count):
        pos, size = struct.unpack('<ii', data[table + i * 32:table + i * 32 + 8])
        name = data[table + i * 32 + 16:table + i * 32 + 32].split(b'\0')[0].decode()
        lumps[name] = data[pos:pos + size]
    return lumps


def write_wad(lumps):
    body, table = b'', b''
    for name, data in sorted(lumps.items()):
        table += struct.pack('<iiiBBH16s', 12 + len(body), len(data), len(data), 0x44, 0, 0, name.encode())
        body += data
    return b'WAD2' + struct.pack('<ii', len(lumps), 12 + len(body)) + body + table


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--palette', type=Path)
    palette = load_palette(ap.parse_args().palette)
    lumps = read_wad(WAD.read_bytes())
    for name, draw in TEXTURES.items():
        lumps[name] = miptex(name, draw(), palette)
    WAD.write_bytes(write_wad(lumps))
    print('%s: %d textures, %d regenerated' % (WAD.name, len(lumps), len(TEXTURES)))


if __name__ == '__main__':
    main()

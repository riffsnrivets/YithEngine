#!/usr/bin/env python3
"""Draw the identity of Yith Engine: icon, start-up picture, menu title, first page of the manual.

    py -3 tools/kimlik/ciz.py        needs Pillow, and LibreQuake for the two menu pictures (ZERO_LIBREQUAKE, see kapi.py)

Everything is drawn from the shapes below, the letters too: no font, no picture of somebody else, except the
background and the characters of the manual page, which are LibreQuake's (sdk/example_lua/gfx/KAYNAK.md).
Written files, all committed:
    tools/kimlik/yith.svg           the icon
    Windows/yith.ico                16-256 px, in the exe
    Quake/qs_bmp.h                  the same for the window on Linux, 48 px
    Quake/zero_splash_png.h         the start-up picture, in the exe
    sdk/example_lua/gfx/*.lmp       menu pictures of LibreQuake that name it, replaced
"""
import io
import os
from pathlib import Path
import struct
import sys

from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import idscan  # noqa: E402

LIBREQUAKE = Path(os.environ.get('ZERO_LIBREQUAKE', ROOT.parent.parent / 'librequake/v0.09-beta/full'))
NIGHT, RIM, SHELL, SHADE, EYE, SLIT = '#0c1219', '#2b4a52', '#c8b48c', '#8a7653', '#f0a030', '#14100a'


def curve(*p, n=24):
    """Points of a Bezier curve of any degree."""
    out = []
    for i in range(n + 1):
        t, q = i / n, list(p)
        while len(q) > 1:
            q = [(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t) for a, b in zip(q, q[1:])]
        out.append(q[0])
    return out


def emblem(small=False):
    """The cone of a Yithian with its one open eye, in a 256 x 256 box: ('poly', points, colour), ('line', points,
    width, colour), ('oval', x, y, rx, ry, colour). small: without the details that turn to mud at 16-32 px."""
    left, right = curve((112, 112), (96, 170), (54, 222)), curve((202, 222), (160, 170), (144, 112))
    shapes = []
    if not small:       # two arms that end in claws
        for m in (lambda x: x, lambda x: 256 - x):
            shapes += [('line', [(m(x), y) for x, y in curve((120, 124), (70, 128), (40, 96), (50, 58))], 11, SHADE),
                       ('line', [(m(x), y) for x, y in curve((50, 62), (28, 48), (34, 26))], 9, SHADE),
                       ('line', [(m(x), y) for x, y in curve((50, 62), (70, 50), (66, 28))], 9, SHADE)]
    shapes += [('poly', left + curve((54, 222), (128, 248), (202, 222)) + right, SHELL)]
    for y, w in ((206, 60), (182, 44), (160, 33)) if not small else ((190, 46),):      # rings of the body
        shapes.append(('line', curve((128 - w, y), (128, y + 16), (128 + w, y)), 14 if small else 6, SHADE))
    r = 1.3 if small else 1
    cy = 80 if small else 78
    shapes += [('oval', 128, cy, 50 * r, 44 * r, SHELL), ('oval', 128, cy, 36 * r, 30 * r, SLIT),
               ('oval', 128, cy, 26 * r, 26 * r, EYE), ('oval', 128, cy, 7 * r, 20 * r, SLIT)]
    return shapes


# letters on a 4 x 6 grid, as strokes
LETTERS = {'Y': (((0, 0), (2, 2.8), (4, 0)), ((2, 2.8), (2, 6))), 'I': (((1, 0), (1, 6)),),
           'T': (((0, 0), (4, 0)), ((2, 0), (2, 6))), 'H': (((0, 0), (0, 6)), ((4, 0), (4, 6)), ((0, 3), (4, 3))),
           'E': (((4, 0), (0, 0), (0, 6), (4, 6)), ((0, 3), (3.2, 3))), 'N': (((0, 6), (0, 0), (4, 6), (4, 0)),),
           'G': (((4, 1), (3, 0), (1, 0), (0, 1), (0, 5), (1, 6), (3, 6), (4, 5), (4, 3), (2.4, 3)),)}


def lettering(text, cx, y, unit, width, colour, gap=2.0):
    """Shapes of text, centred on cx, 6 units high."""
    sizes = [2 if c in ' I' else 4 for c in text]
    x = cx - (sum(sizes) + gap * (len(text) - 1)) * unit / 2
    shapes = []
    for c, size in zip(text, sizes):
        shapes += [('line', [(x + px * unit, y + py * unit) for px, py in s], width, colour) for s in LETTERS.get(c, ())]
        x += (size + gap) * unit
    return shapes


def moved(shapes, dx, dy, k):
    out = []
    for s in shapes:
        if s[0] == 'oval':
            out.append(('oval', s[1] * k + dx, s[2] * k + dy, s[3] * k, s[4] * k, s[5]))
        else:
            out.append((s[0], [(x * k + dx, y * k + dy) for x, y in s[1]], *([s[2] * k] if s[0] == 'line' else []), s[-1]))
    return out


def paint(image, shapes, k=1.0):
    d = ImageDraw.Draw(image)
    for s in moved(shapes, 0, 0, k):
        if s[0] == 'poly':
            d.polygon(s[1], fill=s[2])
        elif s[0] == 'line':
            width = max(1, round(s[2]))
            r = (width - 1) / 2
            d.line(s[1], fill=s[3], width=width)
            for x, y in s[1]:
                d.ellipse((x - r, y - r, x + r, y + r), fill=s[3])
        else:
            d.ellipse((s[1] - s[3], s[2] - s[4], s[1] + s[3], s[2] + s[4]), fill=s[5])
    return image


def drawn(size, background, shapes, scale=4):
    """Shapes in pixels of the result, drawn larger and reduced, for smooth edges."""
    big = Image.new('RGB', (size[0] * scale, size[1] * scale), background)
    return paint(big, shapes, scale).resize(size, Image.LANCZOS)


def icon(size):
    big = 1024
    image = Image.new('RGBA', (big, big), (0, 0, 0, 0))
    d = ImageDraw.Draw(image)
    d.rounded_rectangle((0, 0, big - 1, big - 1), 180, fill=RIM)
    edge = 60 if size <= 32 else 32
    d.rounded_rectangle((edge, edge, big - 1 - edge, big - 1 - edge), 180 - edge, fill=NIGHT)
    return paint(image, emblem(size <= 32), big / 256).resize((size, size), Image.LANCZOS)


def svg():
    out = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">',
           '<rect width="256" height="256" rx="45" fill="%s"/>' % RIM,
           '<rect x="8" y="8" width="240" height="240" rx="37" fill="%s"/>' % NIGHT]
    for s in emblem():
        if s[0] == 'oval':
            out.append('<ellipse cx="%g" cy="%g" rx="%g" ry="%g" fill="%s"/>' % s[1:])
            continue
        points = ' '.join('%.1f,%.1f' % p for p in s[1])
        out.append('<polygon points="%s" fill="%s"/>' % (points, s[2]) if s[0] == 'poly' else
                   '<polyline points="%s" fill="none" stroke="%s" stroke-width="%g" stroke-linecap="round" '
                   'stroke-linejoin="round"/>' % (points, s[3], s[2]))
    return '\n'.join(out + ['</svg>', ''])


def ico(sizes):
    pngs = []
    for size in sizes:
        f = io.BytesIO()
        icon(size).save(f, 'PNG', optimize=True)
        pngs.append(f.getvalue())
    out, pos = struct.pack('<HHH', 0, 1, len(sizes)), 6 + 16 * len(sizes)
    for size, png in zip(sizes, pngs):
        out += struct.pack('<BBBBHHII', size % 256, size % 256, 0, 0, 1, 32, len(png), pos)
        pos += len(png)
    return out + b''.join(pngs)


def c_bytes(data):
    return ''.join(', '.join('0x%02x' % b for b in data[i:i + 16]) + ',\n' for i in range(0, len(data), 16))


def window_bmp():
    """48 px, 256 colours; magenta is transparent (pl_linux.c)."""
    image = icon(48)
    solid = Image.new('RGB', image.size, '#ff00ff')
    solid.paste(image.convert('RGB'), mask=image.getchannel('A').point(lambda a: 255 * (a > 127)))
    f = io.BytesIO()
    solid.quantize(256, dither=Image.Dither.NONE).save(f, 'BMP')
    return f.getvalue()


def splash():
    shapes = moved(emblem(), 512 - 148, 24, 1.16) + lettering('YITH ENGINE', 512, 376, 12, 11, SHELL, 2.4)
    f = io.BytesIO()
    drawn((1024, 512), NIGHT, shapes, 2).quantize(64, dither=Image.Dither.NONE).save(f, 'PNG', optimize=True)
    return f.getvalue()


def lmp(image, palette):
    """A menu picture: each pixel the nearest colour of the palette, without the glowing ones and the transparent one."""
    colours = [tuple(palette[i:i + 3]) for i in range(0, 224 * 3, 3)]
    near = {}
    for _, c in image.getcolors(1 << 20):
        near[c] = min(range(224), key=lambda i: sum((a - b) ** 2 for a, b in zip(colours[i], c)))
    data = image.tobytes()
    return struct.pack('<ii', *image.size) + bytes(near[tuple(data[i:i + 3])] for i in range(0, len(data), 3))


def title(palette):
    w, h = 156, 28
    image = Image.new('RGB', (w, h), '#0f0b07')
    d = ImageDraw.Draw(image)
    d.rectangle((0, 0, w - 1, h - 1), outline='#4b3723')
    d.rectangle((2, 2, w - 3, h - 3), outline='#2f2313')
    # on whole pixels, not smoothed: in-between colours are far from any in the palette
    return lmp(paint(image, lettering('YITH ENGINE', w / 2, 8, 2, 2, EYE)), palette)


MANUAL = ('CONTROLS', '', 'W A S D       move', 'Mouse         look', 'Left button   fire', 'Space         jump',
          '1 / 2         axe / pistol', 'F6 / F9       quick save / load', 'Esc           menu',
          'Alt+Enter     full screen / window', '', 'Kill every enemy to open the exit.')


def manual(files):
    """LibreQuake's empty page with the bottom line of its first page, and our text in its characters."""
    first, empty = bytearray(files['gfx/help0.lmp']), files['gfx/help1.lmp']
    w, h = struct.unpack_from('<ii', first)
    first[8:8 + w * 176] = empty[8:8 + w * 176]
    wad = files['gfx.wad']
    _, count, table = struct.unpack_from('<4sii', wad)
    chars = next(pos for pos, name in ((struct.unpack_from('<i', wad, table + 32 * i)[0],
                                        wad[table + 32 * i + 16:table + 32 * i + 32].split(b'\0')[0].lower())
                                       for i in range(count)) if name == b'conchars')
    for row, text in enumerate(MANUAL):
        x0 = (w - 8 * len(text)) // 2 if row in (0, len(MANUAL) - 1) else 20
        for i, c in enumerate(text.encode('ascii')):
            for y in range(8):
                for x in range(8):
                    p = wad[chars + (c >> 4) * 1024 + y * 128 + (c & 15) * 8 + x]
                    if p:
                        first[8 + (24 + row * 12 + y) * w + x0 + i * 8 + x] = p
    return bytes(first)


def main():
    files = {}
    for pak in ('pak0.pak', 'pak1.pak'):
        files.update(idscan.pak_entries((LIBREQUAKE / 'id1' / pak).read_bytes()))
    gfx = ROOT / 'sdk/example_lua/gfx'
    written = {HERE / 'yith.svg': svg().encode(), ROOT / 'Windows/yith.ico': ico((16, 24, 32, 48, 64, 128, 256)),
               ROOT / 'Quake/qs_bmp.h': c_bytes(window_bmp()).encode(),
               ROOT / 'Quake/zero_splash_png.h': c_bytes(splash()).encode(),
               gfx / 'ttl_main.lmp': title(files['gfx/palette.lmp']), gfx / 'help0.lmp': manual(files)}
    for path, data in written.items():
        path.parent.mkdir(exist_ok=True)
        path.write_bytes(data)
        print('%7d  %s' % (len(data), path.relative_to(ROOT)))


if __name__ == '__main__':
    main()

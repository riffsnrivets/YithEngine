#!/usr/bin/env python3
"""Run: python3 test_zcook_tex.py   (no game executable needed, stdlib only)."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

import zcook_tex as z

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parent.parent
TOOL = ROOT / 'zcook_tex.py'


# ---- synthetic pictures (RGBA bytes, rows top to bottom)

def picture(width, height, fn):
    return z.Image(width, height, bytes(v for y in range(height) for x in range(width)
                                        for v in fn(x, y)))


def gradient(width, height, alpha=255):
    return picture(width, height, lambda x, y: (
        x * 255 // max(1, width - 1), y * 255 // max(1, height - 1), (x * 7 + y * 13) & 255, alpha))


def checkerboard(width, height, cell=4):
    return picture(width, height, lambda x, y: (
        (255, 255, 255, 255) if (x // cell + y // cell) & 1 else (0, 0, 0, 255)))


def sprite(width, height, soft=False):
    """Green disc on transparent magenta; `soft` adds a half-transparent ring."""
    cx, cy, radius = width / 2.0, height / 2.0, min(width, height) * 0.35

    def texel(x, y):
        d = ((x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2) ** 0.5
        if d < radius:
            return (0, 255, 0, 255)
        if soft and d < radius * 1.2:
            return (0, 255, 0, 128)
        return (255, 0, 255, 0)
    return picture(width, height, texel)


def noise(width, height, seed=1):
    state = [seed]

    def texel(x, y):
        out = []
        for _ in range(3):
            state[0] = (state[0] * 1103515245 + 12345) & 0x7fffffff
            out.append(state[0] >> 16 & 255)
        return (out[0], out[1], out[2], 255)
    return picture(width, height, texel)


# ---- an independent PNG encoder, so the reader is not tested against itself

def _filter_row(kind, row, prev, bpp):
    out = bytearray()
    for i, value in enumerate(row):
        a = row[i - bpp] if i >= bpp else 0
        b = prev[i]
        c = prev[i - bpp] if i >= bpp else 0
        if kind == 0:
            pred = 0
        elif kind == 1:
            pred = a
        elif kind == 2:
            pred = b
        elif kind == 3:
            pred = (a + b) // 2
        else:
            p = a + b - c
            pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
            pred = a if pa <= pb and pa <= pc else b if pb <= pc else c
        out.append((value - pred) & 255)
    return bytes(out)


def chunk(kind, body):
    return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))


def make_png(width, height, ctype, rows, filters=(0,), depth=8, palette=None, trns=None,
             interlace=0, bpp=None):
    bpp = bpp or {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype] * (2 if depth == 16 else 1)
    raw = bytearray()
    prev = bytes(len(rows[0]))
    for y, row in enumerate(rows):
        kind = filters[y % len(filters)]
        raw.append(kind)
        raw += _filter_row(kind, row, prev, bpp)
        prev = row
    blob = z.PNG_SIGNATURE + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, depth, ctype,
                                                         0, 0, interlace))
    if palette is not None:
        blob += chunk(b'PLTE', palette)
    if trns is not None:
        blob += chunk(b'tRNS', trns)
    packed = zlib.compress(bytes(raw))
    half = len(packed) // 2     # two IDAT chunks: the reader must join them
    return blob + chunk(b'IDAT', packed[:half]) + chunk(b'IDAT', packed[half:]) + chunk(b'IEND', b'')


def rows_of(image, channels):
    """Rows of an Image in PNG layout for 1 (grey), 2 (grey+alpha), 3 or 4 channels."""
    pick = {1: (0,), 2: (0, 3), 3: (0, 1, 2), 4: (0, 1, 2, 3)}[channels]
    rows = []
    for y in range(image.height):
        row = image.data[y * image.width * 4:(y + 1) * image.width * 4]
        rows.append(bytes(row[x * 4 + c] for x in range(image.width) for c in pick))
    return rows


def make_tga(image, bits=32, rle=False, top_down=False, cross_rows=False, kind=None, id_text=b''):
    """Independent TGA encoder; `cross_rows` lets RLE packets run across scanlines."""
    size = bits // 8
    order = range(image.height) if top_down else range(image.height - 1, -1, -1)
    texels = []
    for y in order:
        for x in range(image.width):
            r, g, b, a = image.data[(y * image.width + x) * 4:(y * image.width + x) * 4 + 4]
            texels.append(bytes((b, g, r, a))[:size])
    body = bytearray()
    if rle:
        lines = [texels] if cross_rows else [texels[i:i + image.width]
                                             for i in range(0, len(texels), image.width)]
        for line in lines:
            i = 0
            while i < len(line):
                run = 1
                while i + run < len(line) and run < 128 and line[i + run] == line[i]:
                    run += 1
                if run > 1:
                    body.append(127 + run)
                    body += line[i]
                else:
                    body.append(0)
                    body += line[i]
                i += run
    else:
        body += b''.join(texels)
    kind = kind if kind is not None else (10 if rle else 2)
    header = struct.pack('<BBBHHBHHHHBB', len(id_text), 0, kind, 0, 0, 0, 0, 0,
                         image.width, image.height, bits, (0x20 if top_down else 0) | (8 if size == 4 else 0))
    return header + id_text + bytes(body)


def colours(image, visible_only=True):
    d = image.data
    return {(d[i], d[i + 1], d[i + 2]) for i in range(0, len(d), 4) if d[i + 3] or not visible_only}


class Base(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def save(self, name, blob):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(blob)
        return path

    def command(self, *args):
        return subprocess.run([sys.executable, str(TOOL), *map(str, args)],
                              capture_output=True, text=True)

    def tree(self):
        return sorted(p.relative_to(self.root).as_posix() for p in self.root.rglob('*') if p.is_file())


class PngTest(Base):
    def test_all_filters_and_colour_types(self):
        source = gradient(23, 9)
        soft = sprite(23, 9, soft=True)
        for filters in ((0,), (1,), (2,), (3,), (4,), (0, 1, 2, 3, 4), (4, 3, 2, 1)):
            with self.subTest(filters=filters):
                self.assertEqual(z.decode_png(make_png(23, 9, 6, rows_of(soft, 4), filters)), soft)
                self.assertEqual(z.decode_png(make_png(23, 9, 2, rows_of(source, 3), filters)), source)
                grey = picture(23, 9, lambda x, y: (x * 11 & 255,) * 3 + (255,))
                self.assertEqual(z.decode_png(make_png(23, 9, 0, rows_of(grey, 1), filters)), grey)
                grey_alpha = picture(23, 9, lambda x, y: (x * 11 & 255,) * 3 + (y * 28 & 255,))
                self.assertEqual(z.decode_png(make_png(23, 9, 4, rows_of(grey_alpha, 2), filters)),
                                 grey_alpha)

    def test_palette_with_trns(self):
        palette = bytes((10, 20, 30, 200, 100, 0, 0, 255, 0, 255, 255, 255))
        trns = bytes((0, 128))      # entry 0 transparent, 1 half, the rest opaque
        rgba = [(10, 20, 30, 0), (200, 100, 0, 128), (0, 255, 0, 255), (255, 255, 255, 255)]
        index = [[(x + y) % 4 for x in range(13)] for y in range(5)]
        want = picture(13, 5, lambda x, y: rgba[index[y][x]])
        for filters in ((0,), (4,), (1, 2, 3)):
            blob = make_png(13, 5, 3, [bytes(r) for r in index], filters, palette=palette, trns=trns)
            self.assertEqual(z.decode_png(blob), want)
        # the same picture with 2 bits per index
        packed = []
        for row in index:
            row = row + [0] * (-len(row) % 4)
            packed.append(bytes(row[i] << 6 | row[i + 1] << 4 | row[i + 2] << 2 | row[i + 3]
                                for i in range(0, len(row), 4)))
        self.assertEqual(z.decode_png(make_png(13, 5, 3, packed, depth=2, palette=palette, trns=trns)),
                         want)
        no_trns = picture(13, 5, lambda x, y: rgba[index[y][x]][:3] + (255,))
        self.assertEqual(z.decode_png(make_png(13, 5, 3, [bytes(r) for r in index], palette=palette)),
                         no_trns)

    def test_colour_key(self):
        source = picture(6, 4, lambda x, y: (255, 0, 255, 255) if x == y else (1, 2, 3, 255))
        blob = make_png(6, 4, 2, rows_of(source, 3), trns=bytes((0, 255, 0, 0, 0, 255)))
        want = picture(6, 4, lambda x, y: (255, 0, 255, 0) if x == y else (1, 2, 3, 255))
        self.assertEqual(z.decode_png(blob), want)

    def test_write_read_round_trip(self):
        for image in (gradient(31, 17), sprite(32, 32), sprite(20, 12, soft=True),
                      checkerboard(16, 16), noise(40, 24), gradient(1, 1), gradient(1, 7)):
            blob = z.encode_png(image)
            self.assertEqual(z.decode_png(blob), image)
            # RGB when opaque, RGBA otherwise, 8 bit, not interlaced
            depth, ctype, _, _, lace = struct.unpack_from('>BBBBB', blob, 24)
            self.assertEqual((depth, ctype, lace), (8, 2 if image.opaque() else 6, 0))
            self.assertEqual(z.encode_png(z.decode_png(blob)), blob)

    def test_unsupported_and_broken(self):
        image = gradient(8, 8)
        rows = rows_of(image, 4)
        wide = [bytes(v for b in row for v in (b, b)) for row in rows]
        cases = [
            (make_png(8, 8, 6, wide, depth=16), '16-bit PNG is not supported'),
            (make_png(8, 8, 6, rows, interlace=1), 'interlaced PNG is not supported'),
            (b'GIF89a' + bytes(40), 'not a PNG file'),
            (make_png(8, 8, 6, rows)[:60], 'truncated'),
            (make_png(8, 8, 6, rows[:5]), 'wrong size'),
            (make_png(8, 8, 3, [bytes(8)] * 8), 'no usable PLTE'),
            (make_png(8, 8, 3, [bytes([5] * 8)] * 8, palette=bytes(9)), 'outside its palette'),
            (make_png(8, 8, 0, [bytes(1)] * 8, depth=1), '1-bit PNG is not supported'),
        ]
        bad_crc = bytearray(make_png(8, 8, 6, rows))
        bad_crc[-20] ^= 1
        cases.append((bytes(bad_crc), 'bad CRC'))
        bad_filter = z.PNG_SIGNATURE + chunk(b'IHDR', struct.pack('>IIBBBBB', 1, 1, 8, 6, 0, 0, 0)) \
            + chunk(b'IDAT', zlib.compress(b'\x07abcd')) + chunk(b'IEND', b'')
        cases.append((bad_filter, 'unknown filter type 7'))
        for blob, message in cases:
            with self.subTest(message=message):
                with self.assertRaises(z.FormatError) as caught:
                    z.decode_png(blob)
                self.assertIn(message, str(caught.exception))


class TgaTest(Base):
    def test_read_variants(self):
        for image in (gradient(19, 7), sprite(16, 16), checkerboard(24, 8, 8)):
            for bits in (24, 32):
                want = image if bits == 32 else z.Image(
                    image.width, image.height,
                    bytes(v if i % 4 != 3 else 255 for i, v in enumerate(image.data)))
                for rle in (False, True):
                    for top_down in (False, True):
                        blob = make_tga(image, bits, rle, top_down, id_text=b'zero')
                        self.assertEqual(z.decode_tga(blob), want)
                self.assertEqual(z.decode_tga(make_tga(image, bits, True, cross_rows=True)), want)

    def test_write_read_round_trip(self):
        for image in (gradient(31, 17), sprite(32, 32), sprite(20, 12, soft=True),
                      checkerboard(16, 16), noise(9, 5), gradient(1, 1), checkerboard(300, 2, 150)):
            for rle in (False, True):
                blob = z.encode_tga(image, rle)
                self.assertEqual(z.decode_tga(blob), image)
                self.assertEqual(blob[2], 10 if rle else 2)
                self.assertEqual(blob[16], 24 if image.opaque() else 32)
                self.assertEqual(z.encode_tga(z.decode_tga(blob), rle), blob)
        flat = checkerboard(300, 2, 150)
        self.assertLess(len(z.encode_tga(flat, True)), len(z.encode_tga(flat)) // 10)

    def test_unsupported_and_broken(self):
        image = gradient(8, 8)
        cases = [
            (make_tga(image, kind=1), 'colour-mapped'),
            (make_tga(image, kind=3), 'greyscale'),
            (make_tga(image, bits=16), '16-bit TGA is not supported'),
            (make_tga(image)[:100], 'truncated'),
            (make_tga(image, rle=True)[:40], 'truncated'),
            (b'\0' * 10, 'truncated'),
        ]
        for blob, message in cases:
            with self.subTest(message=message):
                with self.assertRaises(z.FormatError) as caught:
                    z.decode_tga(blob)
                self.assertIn(message, str(caught.exception))


class CookTest(Base):
    def test_dimensions_and_aspect(self):
        cases = [((256, 128), 128, (128, 64)), ((128, 256), 128, (64, 128)),
                 ((1024, 1024), 128, (128, 128)), ((300, 200), 128, (128, 85)),
                 ((200, 300), 128, (85, 128)), ((129, 3), 128, (128, 3)),
                 ((1000, 1), 128, (128, 1)), ((640, 480), 512, (512, 384)),
                 ((77, 33), 64, (64, 27))]
        for (w, h), limit, want in cases:
            self.assertEqual(z.target_size(w, h, limit), want)
            tw, th = want
            self.assertLessEqual(max(tw, th), limit)
            self.assertLessEqual(abs(tw * h - th * w), max(w, h))   # aspect within one texel
        for (w, h), limit, want in cases[:2] + cases[3:7] + cases[8:]:
            cooked = z.cook(gradient(w, h), limit)
            self.assertEqual((cooked.width, cooked.height), want)

    def test_never_upscales(self):
        for image in (gradient(64, 32), gradient(128, 128), sprite(16, 48), gradient(1, 1)):
            self.assertIs(z.cook(image, 128), image)
            self.assertIs(z.cook(image, 4096), image)
        with self.assertRaises(ValueError):
            z.resize(gradient(8, 8), 16, 8)

    def test_pow2(self):
        self.assertEqual(z.target_size(300, 200, 128, True), (128, 64))
        self.assertEqual(z.target_size(100, 60, None, True), (64, 32))
        self.assertEqual(z.target_size(1, 3, None, True), (1, 2))
        self.assertEqual(z.target_size(64, 16, 128, True), (64, 16))
        cooked = z.cook(gradient(100, 60), 128, pow2=True)
        self.assertEqual((cooked.width, cooked.height), (64, 32))
        cooked = z.cook(gradient(300, 7), 128, pow2=True)
        self.assertEqual((cooked.width, cooked.height), (128, 2))

    def test_box_filter_values(self):
        # 2x2 blocks of a flat colour stay that colour; a 1-texel checker becomes mid grey
        flat = picture(64, 64, lambda x, y: (x // 2 * 8 & 255, y // 2 * 8 & 255, 77, 255))
        half = z.resize(flat, 32, 32)
        self.assertEqual(half, picture(32, 32, lambda x, y: (x * 8 & 255, y * 8 & 255, 77, 255)))
        grey = z.resize(checkerboard(64, 64, 1), 16, 16)
        self.assertEqual(colours(grey), {(128, 128, 128)})
        # a constant picture stays constant through the non-integer resample
        for size in ((7, 5), (50, 33), (3, 1)):
            const = z.resize(picture(100, 67, lambda x, y: (9, 200, 255, 255)), *size)
            self.assertEqual(colours(const), {(9, 200, 255)})
        # exact area average: 3 texels -> 2 weighs the middle texel half and half
        line = z.resize(picture(3, 1, lambda x, y: ((0, 90, 255)[x],) * 3 + (255,)), 2, 1)
        self.assertEqual(line.data, bytes((30, 30, 30, 255, 200, 200, 200, 255)))
        # mean brightness survives (within rounding)
        source = noise(96, 96)
        small = z.resize(source, 20, 20)
        for c in range(3):
            self.assertAlmostEqual(sum(source.data[c::4]) / (96 * 96), sum(small.data[c::4]) / 400,
                                   delta=0.6)

    def test_binary_alpha_stays_binary(self):
        for size, limit in (((256, 256), 128), ((200, 120), 64), ((129, 129), 128), ((90, 70), 32)):
            cooked = z.cook(sprite(*size), limit, colors=16)
            alpha = set(cooked.data[3::4])
            self.assertEqual(alpha, {0, 255})
        soft = z.cook(sprite(200, 200, soft=True), 64)
        self.assertTrue(set(soft.data[3::4]) - {0, 255})   # soft alpha stays soft

    def test_transparent_texels_do_not_bleed(self):
        for soft in (False, True):
            for size, limit in (((256, 256), 128), ((200, 120), 64), ((131, 77), 50)):
                cooked = z.cook(sprite(*size, soft=soft), limit)
                self.assertEqual(colours(cooked), {(0, 255, 0)})    # no magenta in visible texels
                self.assertIn(255, cooked.data[3::4])
                self.assertIn(0, cooked.data[3::4])
                self.assertEqual(colours(cooked, False) - colours(cooked), {(0, 0, 0)})

    def test_colour_count(self):
        source = noise(64, 64)
        self.assertGreater(len(colours(source)), 2000)
        for count in (2, 3, 16, 255, 256):
            for dither in ('none', 'ordered'):
                cooked = z.quantize(source, count, dither)
                self.assertLessEqual(len(colours(cooked)), count)
                self.assertGreater(len(colours(cooked)), count // 2)
                self.assertEqual(cooked.data[3::4], source.data[3::4])
        # few colours already: untouched, even with dithering
        board = checkerboard(32, 32)
        self.assertIs(z.quantize(board, 2, 'ordered'), board)
        # transparent texels keep one slot free and are not changed
        mixed = picture(64, 64, lambda x, y: (x * 4, y * 4, (x ^ y) * 4, 255 if x > 7 else 0))
        cooked = z.quantize(mixed, 16)
        self.assertLessEqual(len(colours(cooked)), 15)
        for i in range(0, len(mixed.data), 4):
            if not mixed.data[i + 3]:
                self.assertEqual(cooked.data[i:i + 4], mixed.data[i:i + 4])
        for bad in (1, 257):
            with self.assertRaises(ValueError):
                z.quantize(source, bad)

    def test_quantize_quality(self):
        source = picture(64, 64, lambda x, y: (x * 4, y * 4, 255 - x * 2 - y * 2, 255))
        cooked = z.quantize(source, 256)
        error = sum((a - b) ** 2 for a, b in zip(source.data, cooked.data)) / (64 * 64 * 3)
        self.assertLess(error, 30)      # RMS under about 5.5 levels
        # nearest-colour search with the grid equals brute force
        palette = z.median_cut({c: 1 for c in colours(noise(40, 40, 5))}, 200)
        nearest = z._Nearest(palette)
        for r, g, b in sorted(colours(noise(30, 30, 9)))[:400]:
            brute = min(palette, key=lambda p: (p[0] - r) ** 2 + (p[1] - g) ** 2 + (p[2] - b) ** 2)
            got = nearest(r, g, b)
            self.assertEqual(sum((x - y) ** 2 for x, y in zip(got, (r, g, b))),
                             sum((x - y) ** 2 for x, y in zip(brute, (r, g, b))))
        # ordered dither really mixes: a smooth ramp cut to 2 colours uses both in the middle
        ramp = picture(64, 16, lambda x, y: (x * 4,) * 3 + (255,))
        plain = z.quantize(ramp, 2)
        mixed = z.quantize(ramp, 2, 'ordered')
        self.assertNotEqual(plain, mixed)
        self.assertLessEqual(len(colours(mixed)), 2)

    def test_deterministic(self):
        source = self.save('in/src.png', z.encode_png(sprite(200, 150, soft=True)))
        noisy = self.save('in/noise.tga', z.encode_tga(noise(150, 90)))
        for path, ext in ((source, 'png'), (noisy, 'tga'), (noisy, 'png')):
            outputs = []
            for run in range(2):
                out = self.root / ('run%d.%s' % (run, ext))
                result = self.command(path, out, '--max-side', 64, '--colors', 32,
                                      '--dither', 'ordered')
                self.assertEqual(result.returncode, 0, result.stderr)
                outputs.append(out.read_bytes())
            self.assertEqual(outputs[0], outputs[1])
            # a different hash seed must not change anything either
            env = dict(os.environ, PYTHONHASHSEED='12345')
            out = self.root / ('seed.' + ext)
            subprocess.run([sys.executable, str(TOOL), str(path), str(out), '--max-side', '64',
                            '--colors', '32', '--dither', 'ordered'], check=True,
                           capture_output=True, env=env)
            self.assertEqual(out.read_bytes(), outputs[0])


class CliTest(Base):
    def test_single_file(self):
        source = self.save('wall.png', z.encode_png(gradient(256, 128)))
        result = self.command(source, self.root / 'out/wall.tga', '--max-side', 128, '--colors', 64,
                              '--rle')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('cooked 256x128 -> 128x64', result.stdout)
        cooked = z.read_image(self.root / 'out/wall.tga')
        self.assertEqual((cooked.width, cooked.height), (128, 64))
        self.assertLessEqual(len(colours(cooked)), 64)
        self.assertEqual((self.root / 'out/wall.tga').read_bytes()[2], 10)
        # within the limit: pixels pass through unchanged
        result = self.command(source, self.root / 'same.png', '--max-side', 512)
        self.assertIn('ok 256x128 -> 256x128', result.stdout)
        self.assertEqual(z.read_image(self.root / 'same.png'), z.read_image(source))
        result = self.command(source, self.root / 'p.png', '--max-side', 100, '--pow2')
        self.assertEqual(z.probe_size(self.root / 'p.png'), (64, 32))
        result = self.command(source, self.root / 'dry.png', '--max-side', 64, '--dry-run')
        self.assertEqual(result.returncode, 0)
        self.assertFalse((self.root / 'dry.png').exists())

    def test_errors(self):
        source = self.save('wall.png', z.encode_png(gradient(16, 16)))
        lace = self.save('lace.png', make_png(8, 8, 6, rows_of(gradient(8, 8), 4), interlace=1))
        mapped = self.save('mapped.tga', make_tga(gradient(8, 8), kind=1))
        for args, code, message in (
                ((lace, self.root / 'o.png', '--max-side', 4), 1, 'interlaced PNG is not supported'),
                ((mapped, self.root / 'o.png', '--max-side', 4), 1, 'colour-mapped'),
                ((self.root / 'none.png', self.root / 'o.png'), 1, 'none.png'),
                ((source, self.root / 'o.jpg', '--max-side', 4), 1, "unsupported file type '.jpg'"),
                ((self.save('a.bmp', b'BM'), self.root / 'o.png'), 1, "unsupported file type '.bmp'"),
                ((source, self.root / 'o.png', '--colors', 1), 2, '--colors must be 2..256'),
                ((source, self.root / 'o.png', '--colors', 300), 2, '--colors must be 2..256'),
                ((source, self.root / 'o.png', '--max-side', 0), 2, '--max-side'),
                ((source, self.root / 'o.png', '--dither', 'fs'), 2, 'invalid choice'),
                ((source,), 2, 'give IN and OUT'),
                (('--game-dir', self.root), 2, 'both --game-dir and --rung'),
                (('--game-dir', self.root, '--rung', 4), 2, 'invalid choice'),
                (('--game-dir', self.root, '--rung', 0, '--max-side', 64), 2, 'batch mode takes no'),
                (('--game-dir', self.root / 'missing', '--rung', 0), 1, 'is not a directory')):
            with self.subTest(args=args[-2:]):
                result = self.command(*args)
                self.assertEqual(result.returncode, code, result.stderr)
                self.assertIn(message, result.stderr)
        self.assertFalse((self.root / 'o.png').exists())
        self.assertFalse((self.root / 'o.jpg').exists())

    def game(self):
        self.save('models/soldier.png', z.encode_png(noise(256, 128)))
        self.save('models/small.png', z.encode_png(gradient(64, 64)))
        self.save('textures/e1m1/wall.tga', make_tga(gradient(600, 300), 24, rle=True))
        self.save('textures/edge.png', z.encode_png(gradient(128, 128)))
        self.save('progs/flame.png', z.encode_png(sprite(160, 320)))
        self.save('progs/readme.txt', b'not a texture')
        self.save('sound/big.png', z.encode_png(gradient(400, 400)))    # not a walked folder
        self.save('big.png', z.encode_png(gradient(400, 400)))
        return self.tree()

    def test_batch(self):
        before = self.game()
        result = self.command('--game-dir', self.root, '--rung', 0)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [
            'ok 64x64 models/small.png',
            'cooked 256x128 -> 128x64 rung0/models/soldier.png',
            'cooked 160x320 -> 64x128 rung0/progs/flame.png',
            'cooked 600x300 -> 128x64 rung0/textures/e1m1/wall.tga',
            'ok 128x128 textures/edge.png',
            'summary: rung 0 (max side 128, colors 256): 5 scanned, 3 cooked, 2 ok, 0 errors'])
        written = sorted(set(self.tree()) - set(before))
        self.assertEqual(written, ['rung0/models/soldier.png', 'rung0/progs/flame.png',
                                   'rung0/textures/e1m1/wall.tga'])
        soldier = z.read_image(self.root / 'rung0/models/soldier.png')
        self.assertEqual((soldier.width, soldier.height), (128, 64))
        self.assertLessEqual(len(colours(soldier)), 256)        # rung 0 defaults to 256 colours
        self.assertGreater(len(colours(z.resize(noise(256, 128), 128, 64))), 256)
        flame = z.read_image(self.root / 'rung0/progs/flame.png')
        self.assertEqual(set(flame.data[3::4]), {0, 255})
        self.assertEqual(colours(flame), {(0, 255, 0)})
        wall = z.read_image(self.root / 'rung0/textures/e1m1/wall.tga')
        self.assertEqual((wall.width, wall.height), (128, 64))
        # a second run gives the same bytes; sources are untouched
        first = {name: (self.root / name).read_bytes() for name in written}
        self.command('--game-dir', self.root, '--rung', 0)
        self.assertEqual(first, {name: (self.root / name).read_bytes() for name in written})
        self.assertEqual(sorted(set(self.tree()) - set(written)), before)

    def test_batch_rung2_only_and_colors(self):
        before = self.game()
        result = self.command('--game-dir', self.root, '--rung', 2)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('cooked 600x300 -> 512x256 rung2/textures/e1m1/wall.tga', result.stdout)
        self.assertIn('colors off): 5 scanned, 1 cooked, 4 ok, 0 errors', result.stdout)
        self.assertEqual(sorted(set(self.tree()) - set(before)), ['rung2/textures/e1m1/wall.tga'])
        result = self.command('--game-dir', self.root, '--rung', 1, '--only', 'models/*',
                              '--colors', 0)
        self.assertIn('2 scanned, 1 cooked, 1 ok', result.stdout)
        soldier = z.read_image(self.root / 'rung1/models/soldier.png')
        self.assertGreater(len(colours(soldier)), 256)          # --colors 0 switches it off
        self.assertFalse((self.root / 'rung1/progs').exists())
        result = self.command('--game-dir', self.root, '--rung', 1, '--only', '*.tga')
        self.assertIn('1 scanned, 1 cooked, 0 ok', result.stdout)

    def test_batch_dry_run_and_errors(self):
        before = self.game()
        result = self.command('--game-dir', self.root, '--rung', 0, '--dry-run')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('cooked 256x128 -> 128x64 rung0/models/soldier.png', result.stdout)
        self.assertIn('3 cooked, 2 ok, 0 errors (dry run, nothing written)', result.stdout)
        self.assertEqual(self.tree(), before)
        # one bad file is reported, the rest is still cooked
        self.save('models/bad.png', make_png(300, 300, 6, rows_of(gradient(300, 1), 4) * 300,
                                             interlace=1))
        self.save('models/junk.tga', b'junk')
        result = self.command('--game-dir', self.root, '--rung', 0)
        self.assertEqual(result.returncode, 1)
        self.assertIn('models/bad.png: ERROR: interlaced PNG is not supported', result.stderr)
        self.assertIn('models/junk.tga: ERROR: TGA is truncated', result.stderr)
        self.assertIn('3 cooked, 2 ok, 2 errors', result.stdout)
        self.assertTrue((self.root / 'rung0/models/soldier.png').exists())
        self.assertFalse((self.root / 'rung0/models/bad.png').exists())


class RepoTextureTest(Base):
    """The real textures in the repo, cooked for rung 0."""

    def test_repo_textures(self):
        limit = z.RUNG_MAX_SIDE[0]
        for rel in ('tools/iqm/soldier/soldier.png', 'tools/iqm/robot.png'):
            path = REPO / rel
            if not path.exists():
                self.skipTest('%s is not in this checkout' % rel)
            source = z.read_image(path)
            self.assertEqual(z.decode_png(z.encode_png(source)), source)
            cooked = z.cook(source, limit, z.RUNG_COLORS[0])
            blob = z.encode_png(cooked)
            self.assertEqual(z.decode_png(blob), cooked)
            self.assertLessEqual(max(cooked.width, cooked.height), limit)
            self.assertEqual((cooked.width, cooked.height),
                             z.target_size(source.width, source.height, limit))
            self.assertLessEqual(len(colours(cooked)), 256)
            print('%s: %dx%d %d bytes (%d colours) -> %dx%d %d bytes (%d colours)%s' % (
                rel, source.width, source.height, path.stat().st_size, len(colours(source)),
                cooked.width, cooked.height, len(blob), len(colours(cooked)),
                '' if max(source.width, source.height) > limit else '  [within limit: batch skips it]'))


if __name__ == '__main__':
    unittest.main()

#!/usr/bin/env python3
"""Zero Engine texture cooker: fits textures to a power-scale rung.

Reads PNG / TGA, downscales with alpha-aware box filtering, optionally reduces
the colours with median cut (output stays truecolour) and writes PNG / TGA that
Quake/image.c loads.  Python 3 standard library only, no engine needed.

  zcook_tex.py IN OUT --max-side 128 [--colors 256] [--dither ordered] [--pow2]
  zcook_tex.py --game-dir DIR --rung R [--only GLOB] [--dry-run]

GPL-2.0-or-later, Zero Engine project, 2026.
"""
from __future__ import annotations

import argparse
from collections import Counter
import fnmatch
from itertools import accumulate
import math
import os
from pathlib import Path
import struct
import sys
import zlib

# Longest texture side per rung (Quake/zero_quality.c, ztiers).  Rung 4 has no limit.
RUNG_MAX_SIDE = {0: 128, 1: 128, 2: 512, 3: 2048}
# Rungs that get a colour reduction by default in batch mode.
RUNG_COLORS = {0: 256, 1: 256}
# Folders under the game directory that batch mode walks.
BATCH_DIRS = ('models', 'textures', 'progs')
EXTENSIONS = ('.png', '.tga')

PNG_SIGNATURE = b'\x89PNG\r\n\x1a\n'
BAYER4 = (0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5)


class FormatError(ValueError):
    """A broken image or one of a kind this tool does not handle."""


class Image:
    """8-bit RGBA picture, rows top to bottom."""

    __slots__ = ('width', 'height', 'data')

    def __init__(self, width, height, data):
        if width < 1 or height < 1:
            raise FormatError('image has no pixels (%dx%d)' % (width, height))
        if len(data) != width * height * 4:
            raise FormatError('pixel data does not match %dx%d' % (width, height))
        self.width, self.height, self.data = width, height, bytes(data)

    def __eq__(self, other):
        return (isinstance(other, Image) and self.width == other.width
                and self.height == other.height and self.data == other.data)

    def opaque(self):
        return self.data[3::4].count(255) == self.width * self.height

    def binary_alpha(self):
        alpha = self.data[3::4]
        return alpha.count(0) + alpha.count(255) == len(alpha)


# ---------------------------------------------------------------- PNG

def _png_chunks(blob):
    if blob[:8] != PNG_SIGNATURE:
        raise FormatError('not a PNG file (bad signature)')
    pos = 8
    while pos < len(blob):
        if pos + 12 > len(blob):
            raise FormatError('PNG is truncated (chunk header)')
        length, kind = struct.unpack_from('>I4s', blob, pos)
        end = pos + 8 + length
        if end + 4 > len(blob):
            raise FormatError('PNG is truncated (%s chunk)' % kind.decode('latin-1'))
        body = blob[pos + 8:end]
        if zlib.crc32(blob[pos + 4:end]) != struct.unpack_from('>I', blob, end)[0]:
            raise FormatError('PNG %s chunk has a bad CRC' % kind.decode('latin-1'))
        yield kind, body
        if kind == b'IEND':
            return
        pos = end + 4
    raise FormatError('PNG is truncated (no IEND chunk)')


def _png_header(body):
    if len(body) != 13:
        raise FormatError('PNG IHDR chunk has the wrong size')
    width, height, depth, ctype, comp, filt, lace = struct.unpack('>IIBBBBB', body)
    if width < 1 or height < 1:
        raise FormatError('PNG has no pixels (%dx%d)' % (width, height))
    return width, height, depth, ctype, comp, filt, lace


def _paeth_row(cur, prev, bpp):
    for i in range(bpp):
        cur[i] = (cur[i] + prev[i]) & 255
    for i in range(bpp, len(cur)):
        a, b, c = cur[i - bpp], prev[i], prev[i - bpp]
        pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - c - c)
        if pa <= pb and pa <= pc:
            cur[i] = (cur[i] + a) & 255
        elif pb <= pc:
            cur[i] = (cur[i] + b) & 255
        else:
            cur[i] = (cur[i] + c) & 255


def _png_unfilter(raw, height, stride, bpp):
    if len(raw) != height * (stride + 1):
        raise FormatError('PNG pixel data has the wrong size (%d bytes, expected %d)'
                          % (len(raw), height * (stride + 1)))
    out = bytearray(height * stride)
    prev = bytes(stride)
    pos = 0
    add = lambda a, b: (a + b) & 255
    for y in range(height):
        kind = raw[pos]
        cur = bytearray(raw[pos + 1:pos + 1 + stride])
        pos += stride + 1
        if kind == 1:
            for c in range(bpp):
                cur[c::bpp] = bytes(accumulate(cur[c::bpp], add))
        elif kind == 2:
            cur = bytearray((a + b) & 255 for a, b in zip(cur, prev))
        elif kind == 3:
            for i in range(bpp):
                cur[i] = (cur[i] + (prev[i] >> 1)) & 255
            for i in range(bpp, stride):
                cur[i] = (cur[i] + ((cur[i - bpp] + prev[i]) >> 1)) & 255
        elif kind == 4:
            _paeth_row(cur, prev, bpp)
        elif kind != 0:
            raise FormatError('PNG row %d uses unknown filter type %d' % (y, kind))
        out[y * stride:(y + 1) * stride] = cur
        prev = cur
    return out


def _unpack_indices(pixels, width, height, depth, stride):
    """Palette indices of 1/2/4 bits per pixel -> one byte per pixel."""
    out = bytearray()
    mask = (1 << depth) - 1
    shifts = range(8 - depth, -1, -depth)
    table = [bytes((v >> s) & mask for s in shifts) for v in range(256)]
    for y in range(height):
        row = b''.join(table[v] for v in pixels[y * stride:(y + 1) * stride])
        out += row[:width]
    return out


def decode_png(blob):
    header = None
    palette = trns = None
    idat = []
    for kind, body in _png_chunks(blob):
        if header is None:
            if kind != b'IHDR':
                raise FormatError('PNG does not start with an IHDR chunk')
            header = _png_header(body)
        elif kind == b'PLTE':
            palette = body
        elif kind == b'tRNS':
            trns = body
        elif kind == b'IDAT':
            idat.append(body)
    if header is None:
        raise FormatError('PNG has no IHDR chunk')
    width, height, depth, ctype, comp, filt, lace = header
    if comp != 0 or filt != 0:
        raise FormatError('PNG uses an unknown compression or filter method')
    if lace != 0:
        raise FormatError('interlaced PNG is not supported (save it non-interlaced)')
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(ctype)
    if channels is None:
        raise FormatError('PNG has unknown colour type %d' % ctype)
    if ctype == 3:
        if depth not in (1, 2, 4, 8):
            raise FormatError('palette PNG has unsupported bit depth %d' % depth)
    elif depth != 8:
        raise FormatError('%d-bit PNG is not supported (only 8 bits per channel)' % depth)
    stride = (width * channels * depth + 7) // 8
    try:
        raw = zlib.decompress(b''.join(idat))
    except zlib.error as error:
        raise FormatError('PNG pixel data is corrupt (%s)' % error) from None
    pixels = _png_unfilter(raw, height, stride, channels)
    count = width * height
    out = bytearray(b'\xff') * (count * 4)
    if ctype == 6:
        out = pixels
    elif ctype == 2:
        out[0::4], out[1::4], out[2::4] = pixels[0::3], pixels[1::3], pixels[2::3]
        if trns is not None:
            if len(trns) != 6:
                raise FormatError('PNG tRNS chunk has the wrong size for RGB')
            key = bytes(trns[1::2])
            for i in range(0, count * 3, 3):
                if pixels[i:i + 3] == key:
                    out[i // 3 * 4 + 3] = 0
    elif ctype == 0:
        out[0::4] = out[1::4] = out[2::4] = pixels
        if trns is not None:
            if len(trns) != 2:
                raise FormatError('PNG tRNS chunk has the wrong size for greyscale')
            table = bytearray(b'\xff') * 256
            table[trns[1]] = 0
            out[3::4] = pixels.translate(table)
    elif ctype == 4:
        out[0::4] = out[1::4] = out[2::4] = pixels[0::2]
        out[3::4] = pixels[1::2]
    else:
        if palette is None or len(palette) % 3 or not palette:
            raise FormatError('palette PNG has no usable PLTE chunk')
        entries = len(palette) // 3
        if entries > 256 or (trns is not None and len(trns) > entries):
            raise FormatError('palette PNG has too many palette or tRNS entries')
        if depth != 8:
            pixels = _unpack_indices(pixels, width, height, depth, stride)
        if max(pixels) >= entries:
            raise FormatError('palette PNG uses an index outside its palette')
        pad = bytes(256 - entries)
        out[0::4] = pixels.translate(palette[0::3] + pad)
        out[1::4] = pixels.translate(palette[1::3] + pad)
        out[2::4] = pixels.translate(palette[2::3] + pad)
        if trns is not None:
            out[3::4] = pixels.translate(trns + b'\xff' * (256 - len(trns)))
    return Image(width, height, out)


def _png_chunk(kind, body):
    return (struct.pack('>I', len(body)) + kind + body
            + struct.pack('>I', zlib.crc32(kind + body)))


def _png_filtered(pixels, height, stride, bpp, kind):
    """The whole picture with one filter type (0 none, 1 sub, 2 up, 4 Paeth)."""
    out = bytearray()
    prev = bytes(stride)
    for y in range(height):
        row = pixels[y * stride:(y + 1) * stride]
        out.append(kind)
        if kind == 0:
            out += row
        elif kind == 1:
            out += row[:bpp]
            out += bytes((a - b) & 255 for a, b in zip(row[bpp:], row))
        elif kind == 2:
            out += bytes((a - b) & 255 for a, b in zip(row, prev))
        else:
            line = bytearray(stride)
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - c - c)
                pred = a if pa <= pb and pa <= pc else b if pb <= pc else c
                line[i] = (row[i] - pred) & 255
            out += line
        prev = row
    return bytes(out)


def encode_png(image):
    """8-bit RGB when every texel is opaque, RGBA otherwise; never interlaced."""
    width, height = image.width, image.height
    if image.opaque():
        ctype, bpp = 2, 3
        pixels = bytearray(width * height * 3)
        pixels[0::3], pixels[1::3], pixels[2::3] = (
            image.data[0::4], image.data[1::4], image.data[2::4])
        pixels = bytes(pixels)
    else:
        ctype, bpp, pixels = 6, 4, image.data
    stride = width * bpp
    # One filter for the whole picture; the smallest stream wins, first on a tie.
    kinds = (0, 1, 2, 4) if width * height <= 512 * 512 else (0, 1, 2)
    best = None
    for kind in kinds:
        packed = zlib.compress(_png_filtered(pixels, height, stride, bpp, kind), 9)
        if best is None or len(packed) < len(best):
            best = packed
    return (PNG_SIGNATURE
            + _png_chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, ctype, 0, 0, 0))
            + _png_chunk(b'IDAT', best) + _png_chunk(b'IEND', b''))


# ---------------------------------------------------------------- TGA

def _tga_header(blob):
    if len(blob) < 18:
        raise FormatError('TGA is truncated (header)')
    (id_length, cmap_type, kind, _cmap_first, _cmap_length, _cmap_size,
     _x, _y, width, height, bits, attributes) = struct.unpack_from('<BBBHHBHHHHBB', blob)
    if kind not in (2, 10):
        names = {0: 'no image data', 1: 'colour-mapped', 3: 'greyscale',
                 9: 'RLE colour-mapped', 11: 'RLE greyscale'}
        raise FormatError('TGA type %d (%s) is not supported (only truecolour types 2 and 10)'
                          % (kind, names.get(kind, 'unknown')))
    if cmap_type != 0:
        raise FormatError('TGA with a colour map is not supported')
    if bits not in (24, 32):
        raise FormatError('%d-bit TGA is not supported (only 24 and 32 bits)' % bits)
    if width < 1 or height < 1:
        raise FormatError('TGA has no pixels (%dx%d)' % (width, height))
    if attributes & 0x10:
        raise FormatError('right-to-left TGA is not supported')
    return id_length, kind, width, height, bits, attributes


def decode_tga(blob):
    id_length, kind, width, height, bits, attributes = _tga_header(blob)
    size = bits // 8
    need = width * height * size
    pos = 18 + id_length
    if kind == 2:
        pixels = blob[pos:pos + need]
    else:
        out = bytearray()
        end = len(blob)
        while len(out) < need:      # packets may cross scanlines, as in the engine
            if pos >= end:
                break
            head = blob[pos]
            count = (head & 127) + 1
            if head & 128:
                out += blob[pos + 1:pos + 1 + size] * count
                pos += 1 + size
            else:
                out += blob[pos + 1:pos + 1 + count * size]
                pos += 1 + count * size
        pixels = bytes(out[:need])
    if len(pixels) != need:
        raise FormatError('TGA is truncated (pixel data)')
    rgba = bytearray(b'\xff') * (width * height * 4)
    rgba[0::4], rgba[1::4], rgba[2::4] = pixels[2::size], pixels[1::size], pixels[0::size]
    if size == 4:
        rgba[3::4] = pixels[3::4]
    if not attributes & 0x20:       # bottom-left origin: flip to top-down
        row = width * 4
        rgba = b''.join(rgba[y * row:(y + 1) * row] for y in range(height - 1, -1, -1))
    return Image(width, height, rgba)


def _tga_rle_row(row, size):
    out = bytearray()
    texels = [row[i:i + size] for i in range(0, len(row), size)]
    count = len(texels)
    i = 0
    while i < count:
        run = 1
        while i + run < count and run < 128 and texels[i + run] == texels[i]:
            run += 1
        if run > 1:
            out.append(127 + run)
            out += texels[i]
            i += run
            continue
        start = i
        i += 1
        while i < count and i - start < 128 and not (i + 1 < count and texels[i] == texels[i + 1]):
            i += 1
        out.append(i - start - 1)
        out += b''.join(texels[start:i])
    return out


def encode_tga(image, rle=False):
    """24-bit when every texel is opaque, 32-bit otherwise; bottom-left origin."""
    width, height = image.width, image.height
    if width > 65535 or height > 65535:
        raise FormatError('%dx%d is too large for a TGA' % (width, height))
    data = image.data
    if image.opaque():
        size, alpha_bits = 3, 0
        pixels = bytearray(width * height * 3)
    else:
        size, alpha_bits = 4, 8
        pixels = bytearray(width * height * 4)
        pixels[3::4] = data[3::4]
    pixels[0::size], pixels[1::size], pixels[2::size] = data[2::4], data[1::4], data[0::4]
    stride = width * size
    rows = [bytes(pixels[y * stride:(y + 1) * stride]) for y in range(height - 1, -1, -1)]
    if rle:
        rows = [_tga_rle_row(row, size) for row in rows]
    header = struct.pack('<BBBHHBHHHHBB', 0, 0, 10 if rle else 2, 0, 0, 0, 0, 0,
                         width, height, size * 8, alpha_bits)
    return header + b''.join(rows)


# ---------------------------------------------------------------- files

def _kind(path):
    ext = os.path.splitext(str(path))[1].lower()
    if ext not in EXTENSIONS:
        raise FormatError("unsupported file type '%s' (use .png or .tga)" % ext)
    return ext


def read_image(path):
    kind = _kind(path)
    blob = Path(path).read_bytes()
    return decode_png(blob) if kind == '.png' else decode_tga(blob)


def encode_image(image, path, rle=False):
    return encode_png(image) if _kind(path) == '.png' else encode_tga(image, rle)


def write_image(image, path, rle=False):
    blob = encode_image(image, path, rle)
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_bytes(blob)
    return len(blob)


def probe_size(path):
    """(width, height) from the header only; the pixels are not decoded."""
    kind = _kind(path)
    with open(path, 'rb') as handle:
        head = handle.read(33)
    if kind == '.png':
        if head[:8] != PNG_SIGNATURE:
            raise FormatError('not a PNG file (bad signature)')
        if len(head) < 33 or head[12:16] != b'IHDR':
            raise FormatError('PNG does not start with an IHDR chunk')
        return _png_header(head[16:29])[:2]
    if len(head) < 18:
        raise FormatError('TGA is truncated (header)')
    width, height = struct.unpack_from('<HH', head, 12)
    if width < 1 or height < 1:
        raise FormatError('TGA has no pixels (%dx%d)' % (width, height))
    return width, height


# ---------------------------------------------------------------- scaling

def _floor_pow2(value):
    return 1 << (value.bit_length() - 1)


def target_size(width, height, max_side=None, pow2=False):
    """Size after cooking: aspect kept, never larger than the source."""
    longest = max(width, height)
    if max_side is not None and longest > max_side:
        width = max(1, (width * max_side * 2 + longest) // (longest * 2))
        height = max(1, (height * max_side * 2 + longest) // (longest * 2))
    if pow2:
        width, height = _floor_pow2(width), _floor_pow2(height)
    return width, height


def _taps(source, target):
    """Exact integer area weights: per output texel (first source index, weights)."""
    taps = []
    for i in range(target):
        low, high = i * source, (i + 1) * source
        first, last = low // target, (high - 1) // target
        taps.append((first, [min((j + 1) * target, high) - max(j * target, low)
                             for j in range(first, last + 1)]))
    return taps


def _halve(plane, width, height, halve_x, halve_y):
    if halve_x and halve_y:
        return [[a + b + c + d for a, b, c, d in
                 zip(top[0::2], top[1::2], low[0::2], low[1::2])]
                for top, low in zip(plane[0::2], plane[1::2])]
    if halve_x:
        return [[2 * (a + b) for a, b in zip(row[0::2], row[1::2])] for row in plane]
    return [[2 * (a + b) for a, b in zip(top, low)]
            for top, low in zip(plane[0::2], plane[1::2])]


def _resample_x(plane, taps):
    out = []
    for row in plane:
        line = []
        for first, weights in taps:
            total = 0
            for weight in weights:
                total += row[first] * weight
                first += 1
            line.append(total)
        out.append(line)
    return out


def _resample_y(plane, taps):
    out = []
    for first, weights in taps:
        line = [v * weights[0] for v in plane[first]]
        for offset in range(1, len(weights)):
            weight = weights[offset]
            line = [a + v * weight for a, v in zip(line, plane[first + offset])]
        out.append(line)
    return out


def resize(image, width, height):
    """Area-average downscale: 2x box steps, then one exact resample.

    Colour is weighted by alpha (premultiplied sums), so the colour hidden in
    transparent texels never reaches the result.  All sums are exact integers
    and are divided once at the end, so no precision is lost between steps.
    """
    if width > image.width or height > image.height:
        raise ValueError('resize never upscales')
    if (width, height) == (image.width, image.height):
        return image
    data, sw, sh = image.data, image.width, image.height
    opaque, binary = image.opaque(), image.binary_alpha()
    channels = [data[c::4] for c in range(4)]
    if opaque:
        flat = [list(channels[c]) for c in range(3)]
    else:
        alpha = channels[3]
        flat = [[v * a for v, a in zip(channels[c], alpha)] for c in range(3)]
        flat.append(list(alpha))
    planes = [[p[y * sw:(y + 1) * sw] for y in range(sh)] for p in flat]
    weight = 1
    while True:
        halve_x = sw % 2 == 0 and sw // 2 >= width
        halve_y = sh % 2 == 0 and sh // 2 >= height
        if not (halve_x or halve_y):
            break
        planes = [_halve(p, sw, sh, halve_x, halve_y) for p in planes]
        sw, sh = (sw // 2 if halve_x else sw), (sh // 2 if halve_y else sh)
        weight *= 4
    if sw != width:
        taps = _taps(sw, width)
        planes = [_resample_x(p, taps) for p in planes]
        weight *= sw
    if sh != height:
        taps = _taps(sh, height)
        planes = [_resample_y(p, taps) for p in planes]
        weight *= sh
    out = bytearray(b'\xff') * (width * height * 4)
    flat = [[v for row in p for v in row] for p in planes]
    if opaque:
        twice = weight * 2
        for c in range(3):
            out[c::4] = bytes((v * 2 + weight) // twice for v in flat[c])
        return Image(width, height, out)
    cover = flat[3]
    if binary:      # majority vote keeps a 0/255 mask crisp
        half = 255 * weight
        alpha = bytes(255 if v * 2 >= half else 0 for v in cover)
    else:
        twice = weight * 2
        alpha = bytes((v * 2 + weight) // twice for v in cover)
    out[3::4] = alpha
    for c in range(3):
        out[c::4] = bytes(min(255, (v * 2 + a) // (a * 2)) if keep else 0
                          for v, a, keep in zip(flat[c], cover, alpha))
    return Image(width, height, out)


# ---------------------------------------------------------------- colours

def _box(items):
    """(score, axis, items): score is about the squared error the box holds."""
    population = sum(count for _, count in items)
    best_range, axis = -1, 0
    for channel in range(3):
        values = [colour[channel] for colour, _ in items]
        spread = max(values) - min(values)
        if spread > best_range:
            best_range, axis = spread, channel
    return (best_range * best_range * population, axis, items)


def median_cut(histogram, colors):
    """Palette of at most `colors` RGB tuples from {(r, g, b): count}."""
    items = sorted(histogram.items())
    if len(items) <= colors:
        return [colour for colour, _ in items]
    boxes = [_box(items)]
    while len(boxes) < colors:
        pick, best = -1, 0
        for index, box in enumerate(boxes):
            if len(box[2]) > 1 and box[0] > best:
                pick, best = index, box[0]
        if pick < 0:
            break
        _, axis, members = boxes[pick]
        members = sorted(members, key=lambda item: (item[0][axis], item[0]))
        half = sum(count for _, count in members) / 2
        running, cut = 0, 1
        for index, (_, count) in enumerate(members):
            running += count
            if running >= half:
                cut = index + 1
                break
        cut = max(1, min(len(members) - 1, cut))
        boxes[pick:pick + 1] = [_box(members[:cut]), _box(members[cut:])]
    palette = []
    for _, _, members in boxes:
        population = sum(count for _, count in members)
        palette.append(tuple(
            (2 * sum(colour[c] * count for colour, count in members) + population)
            // (2 * population) for c in range(3)))
    return palette


class _Nearest:
    """Exact nearest palette entry (lowest index on a tie), with a 16^3 grid."""

    def __init__(self, palette):
        self.palette = palette
        self.cells = {}
        self.cache = {}

    def _cell(self, key):
        # centre of the cell in doubled units; every point is within `reach` of it
        cr, cg, cb = (((key >> 8) & 15) * 32 + 15, ((key >> 4) & 15) * 32 + 15,
                      (key & 15) * 32 + 15)
        dist = [math.sqrt((2 * r - cr) ** 2 + (2 * g - cg) ** 2 + (2 * b - cb) ** 2)
                for r, g, b in self.palette]
        reach = min(dist) + 2 * 15 * math.sqrt(3) + 1e-6
        # a superset of candidates is harmless, so float rounding cannot change results
        found = [(i,) + self.palette[i] for i, d in enumerate(dist) if d <= reach]
        self.cells[key] = found
        return found

    def __call__(self, r, g, b):
        colour = (r << 16) | (g << 8) | b
        hit = self.cache.get(colour)
        if hit is None:
            key = ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4)
            candidates = self.cells.get(key) or self._cell(key)
            best, hit = 1 << 30, None
            for _, pr, pg, pb in candidates:
                d = (r - pr) ** 2 + (g - pg) ** 2 + (b - pb) ** 2
                if d < best:
                    best, hit = d, (pr, pg, pb)
            self.cache[colour] = hit
        return hit


def quantize(image, colors, dither='none'):
    """Reduce the visible colours to at most `colors`; alpha is left alone.

    Texels with alpha 0 are not counted and not changed, but when there are any
    one palette slot is kept free for them, so a later palette format still fits.
    """
    if not 2 <= colors <= 256:
        raise ValueError('colors must be 2..256')
    if dither not in ('none', 'ordered'):
        raise ValueError("dither must be 'none' or 'ordered'")
    data = image.data
    alpha = data[3::4]
    visible = Counter(colour for colour, a in
                      zip(zip(data[0::4], data[1::4], data[2::4]), alpha) if a)
    budget = colors - 1 if alpha.count(0) else colors
    if len(visible) <= budget:
        return image
    nearest = _Nearest(median_cut(visible, budget))
    out = bytearray(data)
    if dither == 'none':
        table = {colour: nearest(*colour) for colour in sorted(visible)}
        for i, a in enumerate(alpha):
            if a:
                p = i * 4
                out[p:p + 3] = table[(data[p], data[p + 1], data[p + 2])]
        return Image(image.width, image.height, out)
    # 4x4 Bayer; the swing is about half a step of an even palette of this size
    levels = max(n for n in range(1, 7) if n ** 3 <= budget)
    spread = 255 // levels // 2
    offsets = [(2 * v - 15) * spread // 32 for v in BAYER4]
    width = image.width
    for i, a in enumerate(alpha):
        if a:
            p = i * 4
            off = offsets[((i // width) & 3) * 4 + (i % width & 3)]
            r, g, b = data[p] + off, data[p + 1] + off, data[p + 2] + off
            out[p:p + 3] = nearest(0 if r < 0 else 255 if r > 255 else r,
                                   0 if g < 0 else 255 if g > 255 else g,
                                   0 if b < 0 else 255 if b > 255 else b)
    return Image(image.width, image.height, out)


def cook(image, max_side=None, colors=None, dither='none', pow2=False):
    """Downscale, then reduce colours.  Returns a new Image (or the same one)."""
    if max_side is not None and max_side < 1:
        raise ValueError('max_side must be at least 1')
    width, height = target_size(image.width, image.height, max_side, pow2)
    image = resize(image, width, height)
    if colors:
        image = quantize(image, colors, dither)
    return image


# ---------------------------------------------------------------- CLI

def _batch_files(game_dir, only):
    found = []
    for top in BATCH_DIRS:
        base = game_dir / top
        if not base.is_dir():
            continue
        for folder, subdirs, names in os.walk(base):
            subdirs.sort()
            for name in names:
                if name.lower().endswith(EXTENSIONS):
                    path = Path(folder) / name
                    rel = path.relative_to(game_dir).as_posix()
                    if only and not (fnmatch.fnmatch(rel, only) or fnmatch.fnmatch(name, only)):
                        continue
                    found.append((rel, path))
    return sorted(found)


def run_batch(args, out=sys.stdout, err=sys.stderr):
    game_dir = Path(args.game_dir)
    if not game_dir.is_dir():
        print('zcook_tex: error: %s is not a directory' % game_dir, file=err)
        return 1
    limit = RUNG_MAX_SIDE[args.rung]
    colors = RUNG_COLORS.get(args.rung) if args.colors is None else args.colors
    rung_dir = 'rung%d' % args.rung
    cooked = fine = errors = 0
    files = _batch_files(game_dir, args.only)
    for rel, path in files:
        target = rung_dir + '/' + rel
        try:
            width, height = probe_size(path)
            if max(width, height) <= limit:
                fine += 1
                print('ok %dx%d %s' % (width, height, rel), file=out)
                continue
            image = cook(read_image(path), limit, colors, args.dither, args.pow2)
            if not args.dry_run:
                write_image(image, game_dir / rung_dir / rel, args.rle)
            cooked += 1
            print('cooked %dx%d -> %dx%d %s' % (width, height, image.width, image.height, target),
                  file=out)
        except (FormatError, OSError) as error:
            errors += 1
            print('%s: ERROR: %s' % (rel, error), file=err)
    print('summary: rung %d (max side %d, colors %s): %d scanned, %d cooked, %d ok, %d errors%s'
          % (args.rung, limit, colors or 'off', len(files), cooked, fine, errors,
             ' (dry run, nothing written)' if args.dry_run else ''), file=out)
    return 1 if errors else 0


def run_single(args, out=sys.stdout, err=sys.stderr):
    try:
        _kind(args.output)
        source = read_image(args.input)
        image = cook(source, args.max_side, args.colors, args.dither, args.pow2)
        size = 0 if args.dry_run else write_image(image, args.output, args.rle)
    except (FormatError, OSError) as error:
        print('zcook_tex: error: %s: %s' % (args.input, error), file=err)
        return 1
    print('%s %dx%d -> %dx%d %s%s' % (
        'ok' if image is source else 'cooked', source.width, source.height,
        image.width, image.height, args.output,
        ' (dry run, nothing written)' if args.dry_run else ' (%d bytes)' % size), file=out)
    return 0


def main(argv=None) -> int:
    # a file name the console cannot show must not stop a batch (review finding 1)
    for _s in (sys.stdout, sys.stderr):
        try:
            _s.reconfigure(errors='backslashreplace')
        except (AttributeError, ValueError):
            pass
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('input', nargs='?', help='source .png or .tga (single file mode)')
    parser.add_argument('output', nargs='?', help='cooked .png or .tga (single file mode)')
    parser.add_argument('--max-side', type=int, metavar='N',
                        help='longest side after cooking (single file mode)')
    parser.add_argument('--colors', type=int, metavar='C',
                        help='median-cut to at most C colours, 2..256 (0 = off; '
                             'rungs 0 and 1 default to 256)')
    parser.add_argument('--dither', choices=('none', 'ordered'), default='none',
                        help='dithering for --colors (ordered = 4x4 Bayer)')
    parser.add_argument('--pow2', action='store_true',
                        help='round each side down to a power of two')
    parser.add_argument('--rle', action='store_true', help='write TGA output run-length encoded')
    parser.add_argument('--game-dir', metavar='DIR', help='game directory (batch mode)')
    parser.add_argument('--rung', type=int, choices=sorted(RUNG_MAX_SIDE),
                        help='power-scale rung to cook for (batch mode)')
    parser.add_argument('--only', metavar='GLOB',
                        help='batch mode: only files whose relative path or name matches')
    parser.add_argument('--dry-run', action='store_true', help='report, write nothing')
    args = parser.parse_args(argv)

    if args.colors is not None and args.colors != 0 and not 2 <= args.colors <= 256:
        parser.error('--colors must be 2..256 (or 0 for off)')
    if args.max_side is not None and args.max_side < 1:
        parser.error('--max-side must be at least 1')
    if args.game_dir is not None or args.rung is not None:
        if args.game_dir is None or args.rung is None:
            parser.error('batch mode needs both --game-dir and --rung')
        if args.input is not None or args.max_side is not None:
            parser.error('batch mode takes no IN/OUT or --max-side (the rung sets the limit)')
        return run_batch(args)
    if args.input is None or args.output is None:
        parser.error('give IN and OUT, or --game-dir DIR --rung R')
    if args.only is not None:
        parser.error('--only belongs to batch mode')
    return run_single(args)


if __name__ == '__main__':
    sys.exit(main())

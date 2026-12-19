#!/usr/bin/env python3
r"""
Task N — Quake Zero Pixel-Art Decal Atlas Generator & Validator
Working folder: C:\Quake Zero\zero_engine\team\N_antigravity\

Generates:
1. zero_decals.png (256x64 RGBA):
   - 4 cells of 64x64 side-by-side:
     [0] Bullet hole (kursun deligi)
     [1] Blood splatter (kan lekesi)
     [2] Explosion scorch (patlama yanigi)
     [3] Spare / empty (yedek - tamamen seffaf)
   - True 16x16 art resolution per cell, scaled 4x nearest-neighbor (each art pixel = 4x4 block).
   - Outer 4 pixels (1 art pixel border) of every 64x64 cell are 100% transparent.
   - All RGB colors strictly from id1/gfx/palette.lmp indices 0..223 (no fullbrights 224..255).
   - 1-bit alpha only (0 or 255), except the scorch cell: scorch_cell.py rewrites it with
     soot density as alpha (the engine draws scorch with a darkening blend).
   - Asymmetrical silhouettes & dithered/pixel-notched edges.

2. zero_decals_preview.png:
   - Shows zero_decals.png scaled 4x (1024x256) over an authentic Quake stone wall
     texture extracted from id1/PAK0.PAK (maps/start.bsp), plus a multi-decal wall
     showcase panel below it.
"""

import argparse
import os
import struct
from PIL import Image, ImageDraw

# The palette and the preview wall texture are id Software's: they are read from the user's
# own PAK0 (--pak, or ZERO_PAK0) and never written into the repository.
PAK0_PATH = os.environ.get("ZERO_PAK0", r"C:\Quake Zero\id1\PAK0.PAK")
OUT_DIR = os.path.dirname(os.path.abspath(__file__))
OUT_DECALS = os.path.join(OUT_DIR, "zero_decals.png")
OUT_PREVIEW = os.path.join(OUT_DIR, "zero_decals_preview.png")


def read_pak_entries(pak_path):
    with open(pak_path, "rb") as f:
        magic, dir_offset, dir_len = struct.unpack("<4sii", f.read(12))
        if magic != b"PACK":
            raise ValueError(f"Invalid PAK magic: {magic}")
        f.seek(dir_offset)
        entries = {}
        for _ in range(dir_len // 64):
            raw_name, offset, length = struct.unpack("<56sii", f.read(64))
            name = raw_name.split(b"\x00", 1)[0].decode("ascii", errors="ignore")
            entries[name] = (offset, length)
        return entries


def load_quake_palette(pak_path):
    entries = read_pak_entries(pak_path)
    if "gfx/palette.lmp" not in entries:
        raise FileNotFoundError("gfx/palette.lmp not found in PAK0.PAK")
    off, length = entries["gfx/palette.lmp"]
    with open(pak_path, "rb") as f:
        f.seek(off)
        pal_bytes = f.read(length)
    palette = [
        (pal_bytes[i * 3], pal_bytes[i * 3 + 1], pal_bytes[i * 3 + 2])
        for i in range(256)
    ]
    return palette


def extract_bsp_miptex(pak_path, bsp_name, tex_name, palette):
    entries = read_pak_entries(pak_path)
    bsp_off, _ = entries[bsp_name]
    with open(pak_path, "rb") as f:
        f.seek(bsp_off)
        _version = struct.unpack("<i", f.read(4))[0]
        lumps = [struct.unpack("<ii", f.read(8)) for _ in range(15)]
        tex_lump_off, _tex_lump_len = lumps[2]
        f.seek(bsp_off + tex_lump_off)
        num_miptex = struct.unpack("<i", f.read(4))[0]
        mip_offsets = [struct.unpack("<i", f.read(4))[0] for _ in range(num_miptex)]
        for mo in mip_offsets:
            if mo < 0:
                continue
            base = bsp_off + tex_lump_off + mo
            f.seek(base)
            raw_name, w, h, m0, _m1, _m2, _m3 = struct.unpack("<16sIIIIII", f.read(40))
            tname = raw_name.split(b"\x00", 1)[0].decode("ascii", errors="ignore")
            if tname.lower() == tex_name.lower():
                f.seek(base + m0)
                indices = f.read(w * h)
                img = Image.new("RGBA", (w, h))
                px = img.load()
                for y in range(h):
                    for x in range(w):
                        idx = indices[y * w + x]
                        # Clamp any fullbright index on the preview wall just in case
                        if idx >= 224:
                            idx = idx % 224
                        r, g, b = palette[idx]
                        px[x, y] = (r, g, b, 255)
                return img
    raise KeyError(f"Texture {tex_name} not found in {bsp_name}")


# ---------------------------------------------------------------------------
# 16x16 Art Grids (Row 0 and Row 15, Col 0 and Col 15 MUST be '.' transparent)
# ---------------------------------------------------------------------------

# Cell 0: Bullet Hole (Kursun Deligi)
# Compact (~9x9 art px) dark impact pit in center + broken/notched light-grey stone rim
# Asymmetric with spall notches and broken rim segments.
BULLET_MAP = {
    ".": None,
    "0": 0,    # (  0,   0,   0) pitch black core cavity
    "1": 1,    # ( 15,  15,  15) deep shadow pit
    "2": 2,    # ( 31,  31,  31) inner dark bevel
    "3": 3,    # ( 47,  47,  47) dark grey fracture
    "4": 4,    # ( 63,  63,  63) mid-dark grey crack
    "5": 5,    # ( 75,  75,  75) medium-dark stone edge
    "6": 6,    # ( 91,  91,  91) medium grey stone edge
    "7": 7,    # (107, 107, 107) chipped grey rim
    "8": 8,    # (123, 123, 123) light-mid grey rim
    "9": 9,    # (139, 139, 139) chipped light grey highlight
    "A": 10,   # (155, 155, 155) sharp spall highlight
}

BULLET_GRID = [
    "................",  # 0 (margin)
    "................",  # 1
    "................",  # 2
    "......79.6......",  # 3  notched top grey rim
    ".....952138.5...",  # 4  chipped upper-left rim + spall speck
    "....83100027....",  # 5
    "...6410000139...",  # 6  deep dark core + asymmetric rim
    "....20000014A6..",  # 7  left notch + right chipped highlight
    "...7310000258...",  # 8
    "....94210137....",  # 9
    ".....684359.4...",  # 10 broken lower rim + chip
    "......5..76.....",  # 11 jagged bottom notches
    "................",  # 12
    "................",  # 13
    "................",  # 14
    "................",  # 15 (margin)
]

# Cell 1: Blood Splatter (Kan Lekesi)
# Irregular droplet splatter using Quake Palette Row 4 (indices 64..79)
# Asymmetric central splash with radial lobes, coagulated dark core, and droplets.
BLOOD_MAP = {
    ".": None,
    "a": 66,   # ( 23,   0,   0) deepest coagulated blood
    "b": 68,   # ( 39,   0,   0) very dark blood
    "c": 70,   # ( 55,   0,   0) dark crimson
    "d": 72,   # ( 71,   0,   0) rich dark red
    "e": 74,   # ( 87,   0,   0) medium blood red
    "f": 76,   # (103,   0,   0) bright blood red
    "g": 78,   # (119,   0,   0) fresh arterial splash
    "h": 79,   # (127,   0,   0) brightest non-fullbright blood highlight
}

BLOOD_GRID = [
    "................",  # 0 (margin)
    ".....fgh........",  # 1  upper-left splash crest
    ".....hgfe..fe...",  # 2
    "...g..fedcbdc...",  # 3  detached drop + upper-right lobe
    "....fhedcbaab.f.",  # 4
    "...ghfedcbaabde.",  # 5
    "..fhedcbbaabcfe.",  # 6  wide asymmetric splash + dark core
    "...fedcbbaabdc..",  # 7
    ".gfhedcbaabdcfe.",  # 8  left arterial jet + right lobe
    "..fe..dcbbaefhg.",  # 9  deep notch on lower-left
    ".....fedcbbdfge.",  # 10
    "....gfedc..cbe..",  # 11 split lower trails + gap
    "....fe.dc....d..",  # 12 dripping lobes + satellite drop
    ".....d..b.......",  # 13 lower drip tip
    "................",  # 14
    "................",  # 15 (margin)
]

# Cell 2: Explosion Scorch (Patlama Yanigi)
# Dark brown-black charred blast center, warm soot mid-ring, organic dithered edges.
# Uses Quake Palette Row 0 (0, 1), Row 1 (16..19), Row 6 (96), Row 7 (112..113), Row 10 (173..175).
SCORCH_MAP = {
    ".": None,
    "0": 0,    # (  0,   0,   0) pure black blast center
    "k": 112,  # ( 11,   7,   0) pitch brown-black char
    "m": 16,   # ( 15,  11,   7) deep dark soot
    "1": 1,    # ( 15,  15,  15) dark charcoal ash
    "n": 17,   # ( 23,  15,  11) dark charred brown
    "p": 174,  # ( 27,  19,  15) warm dark soot
    "q": 18,   # ( 31,  23,  11) scorched umber
    "r": 96,   # ( 35,  19,   7) burnt rust-brown char
    "s": 19,   # ( 39,  27,  15) medium-dark soot brown
    "t": 173,  # ( 39,  31,  23) dusty char brown
}

SCORCH_GRID = [
    "................",  # 0 (margin)
    "......q..n......",  # 1  top dithered blast specks
    "....p.nmkmp.q...",  # 2  dithered upper edge
    "...q.mk000km.p..",  # 3
    "..s.nk00000knp..",  # 4
    "..pqk0000000kms.",  # 5  asymmetric right blast lobe
    ".q.mk00000000kn.",  # 6  deep black-brown core
    "..nmk00000000km.",  # 7
    ".p.mk0000000kmp.",  # 8
    "..q.nk000000kmq.",  # 9
    "...p.mk0000kmns.",  # 10
    "..q..nmk00kmnp..",  # 11 jagged dithered lower skirt
    "...s.p.n.q.p.q..",  # 12 dithered soot dissolution
    ".....q...p..n...",  # 13 bottom soot specks
    "................",  # 14
    "................",  # 15 (margin)
]

# Cell 3: Spare (Yedek - bos birakilabilir)
SPARE_MAP = {".": None}
SPARE_GRID = ["................" for _ in range(16)]


def render_cell_64(grid, cmap, palette, scale=4):
    assert len(grid) == 16, f"Expected 16 rows, got {len(grid)}"
    cell = Image.new("RGBA", (16 * scale, 16 * scale), (0, 0, 0, 0))
    px = cell.load()
    for ay, row in enumerate(grid):
        assert len(row) == 16, f"Row {ay} length {len(row)} != 16"
        for ax, ch in enumerate(row):
            pal_idx = cmap[ch]
            if pal_idx is None:
                rgba = (0, 0, 0, 0)
            else:
                assert 0 <= pal_idx < 224, f"Fullbright or invalid index {pal_idx} used!"
                r, g, b = palette[pal_idx]
                rgba = (r, g, b, 255)
            for dy in range(scale):
                for dx in range(scale):
                    px[ax * scale + dx, ay * scale + dy] = rgba
    return cell


def build_zero_decals(palette):
    atlas = Image.new("RGBA", (256, 64), (0, 0, 0, 0))
    cells = [
        render_cell_64(BULLET_GRID, BULLET_MAP, palette),
        render_cell_64(BLOOD_GRID, BLOOD_MAP, palette),
        render_cell_64(SCORCH_GRID, SCORCH_MAP, palette),
        render_cell_64(SPARE_GRID, SPARE_MAP, palette),
    ]
    for i, c in enumerate(cells):
        atlas.paste(c, (i * 64, 0))
    atlas.save(OUT_DECALS, "PNG")
    return atlas, cells


def validate_zero_decals(img_path, palette):
    img = Image.open(img_path)
    assert img.size == (256, 64), f"Expected 256x64, got {img.size}"
    assert img.mode == "RGBA", f"Expected RGBA, got {img.mode}"
    px = img.load()

    valid_rgb = set(palette[:224])
    fullbright_rgb = set(palette[224:]) - valid_rgb

    # 1. Check 1-bit alpha & palette membership
    opaque_counts = [0, 0, 0, 0]
    used_colors_per_cell = [set(), set(), set(), set()]
    for y in range(64):
        for x in range(256):
            r, g, b, a = px[x, y]
            cell_idx = x // 64
            cx = x % 64
            assert a in (0, 255) or cell_idx == 2, f"Non-1-bit alpha {a} at ({x},{y})"
            # 2. Check outer 4-pixel transparent margin on every 64x64 cell
            if cx < 4 or cx >= 60 or y < 4 or y >= 60:
                assert a == 0, f"Margin violation in cell {cell_idx} at ({cx},{y}): alpha={a}"
            if a == 255 and cell_idx != 2:
                assert (r, g, b) in valid_rgb, (
                    f"Color {(r, g, b)} at ({x},{y}) not in Quake palette[0..223]! "
                    f"(In fullbrights? {(r, g, b) in fullbright_rgb})"
                )
                opaque_counts[cell_idx] += 1
                used_colors_per_cell[cell_idx].add((r, g, b))

    # 3. Check 4x4 crisp art-pixel blocks
    for cell_idx in range(4):
        x0 = cell_idx * 64
        for ay in range(16):
            for ax in range(16):
                ref_rgba = px[x0 + ax * 4, ay * 4]
                for dy in range(4):
                    for dx in range(4):
                        cur_rgba = px[x0 + ax * 4 + dx, ay * 4 + dy]
                        assert cur_rgba == ref_rgba, (
                            f"4x4 block mismatch in cell {cell_idx} art({ax},{ay})"
                        )

    # 4. Check asymmetry for cells 0, 1, 2
    for cell_idx in range(3):
        x0 = cell_idx * 64
        h_sym = True
        v_sym = True
        for y in range(64):
            for x in range(64):
                if px[x0 + x, y] != px[x0 + (63 - x), y]:
                    h_sym = False
                if px[x0 + x, y] != px[x0 + x, 63 - y]:
                    v_sym = False
        assert not h_sym and not v_sym, f"Cell {cell_idx} is symmetric (h={h_sym}, v={v_sym})!"

    print("=== VALIDATION PASSED ===")
    for i, name in enumerate(["0:Bullet", "1:Blood", "2:Scorch", "3:Spare"]):
        print(
            f"  Cell {name}: {opaque_counts[i]:4d} opaque px "
            f"({opaque_counts[i] // 16:3d} art px), "
            f"{len(used_colors_per_cell[i]):2d} unique Quake palette colors"
        )


def build_preview(atlas, cells, palette):
    # Extract authentic Quake warm brown stone wall texture (wiz1_4) from id1/PAK0.PAK
    wall_tile = extract_bsp_miptex(PAK0_PATH, "maps/start.bsp", "wiz1_4", palette)

    # Scale wall_tile 16x nearest-neighbor so 1 wall texel == 1 decal art-pixel at 4x (16x16 screen px),
    # matching the exact world-space texel ratio in referans_motor_ciktisi.png!
    wall_tile_16x = wall_tile.resize((wall_tile.width * 16, wall_tile.height * 16), Image.NEAREST)

    # Preview dimensions: 1024 x 640
    # Top band (y = 0..255): Exact 4x scaled zero_decals.png (1024x256) over Quake stone wall
    # Bottom band (y = 256..639): Multi-row wall showcase on wiz1_4 (matching referans_motor_ciktisi.png)
    W, H = 1024, 640
    preview = Image.new("RGBA", (W, H), (0, 0, 0, 255))

    for y in range(0, H, wall_tile_16x.height):
        for x in range(0, W, wall_tile_16x.width):
            preview.paste(wall_tile_16x, (x, y))

    # 1. Paste 4x scaled zero_decals.png (1024x256) onto the top band
    atlas_4x = atlas.resize((1024, 256), Image.NEAREST)
    preview.alpha_composite(atlas_4x, (0, 0))

    draw = ImageDraw.Draw(preview)
    border_col = palette[8] + (255,)  # Quake grey
    dark_bg = palette[0] + (255,)
    text_col = palette[110] + (255,)  # Quake golden yellow (non-fullbright index 110)

    for i in range(1, 4):
        x = i * 256
        for y in range(0, 256, 8):
            draw.line([(x, y), (x, min(y + 4, 255))], fill=border_col, width=2)

    labels = [
        "1) KURSUN DELIGI (64x64 -> 4x)",
        "2) KAN LEKESI (64x64 -> 4x)",
        "3) PATLAMA YANIGI (64x64 -> 4x)",
        "4) YEDEK / BOS (64x64 -> 4x)",
    ]
    for i, lbl in enumerate(labels):
        x0 = i * 256 + 8
        draw.rectangle([x0, 6, x0 + 236, 24], fill=dark_bg)
        draw.text((x0 + 6, 9), lbl, fill=text_col)

    # Separator bar at y = 256
    draw.rectangle([0, 256, W, 282], fill=dark_bg)
    draw.text(
        (12, 263),
        "id1 Duvar Dokusu (wiz1_4) Uzerinde Gorunum - 4x Buyutulmus Atlas (Ust) ve Sahne Dizilimi (Alt)",
        fill=text_col,
    )

    # 2. Place repeated decal rows on the bottom wall (like referans_motor_ciktisi.png)
    cells_2x = [c.resize((128, 128), Image.NEAREST) for c in cells[:3]]
    row_offsets = [
        (296, [2, 1, 0, 2, 1, 0, 2]),
        (464, [0, 2, 1, 0, 2, 1, 0]),
    ]
    for ry, seq in row_offsets:
        for idx, c_id in enumerate(seq):
            px_x = 16 + idx * 142
            preview.alpha_composite(cells_2x[c_id], (px_x, ry))

    preview.convert("RGB").save(OUT_PREVIEW, "PNG")
    print(f"Saved {OUT_DECALS} and {OUT_PREVIEW}")


def main():
    global PAK0_PATH
    parser = argparse.ArgumentParser(description="Generate and validate zero_decals.png")
    parser.add_argument("--pak", default=PAK0_PATH, help="your own id1 PAK0.PAK")
    PAK0_PATH = parser.parse_args().pak
    palette = load_quake_palette(PAK0_PATH)
    atlas, cells = build_zero_decals(palette)
    import scorch_cell
    scorch_cell.patch(OUT_DECALS)
    validate_zero_decals(OUT_DECALS, palette)
    build_preview(atlas, cells, palette)


if __name__ == "__main__":
    main()

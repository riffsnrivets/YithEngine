"""
Quake Zero Engine - Procedural Humanoid Soldier Generator + Exporter + Preview Renderer (Task Q)
Run inside Blender:
  blender --background --python create_soldier.py
"""

import os
import sys
import math
import struct
import zlib

import bpy
import bmesh
from mathutils import Vector, Euler, Quaternion, Matrix

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import zero_export_skel
import iqm_check

OUT_DIR = os.path.join(SCRIPT_DIR, "out")
MODELS_DIR = os.path.join(OUT_DIR, "models")
# The Quake palette is id Software's and is not in the repository: it is read from the user's
# own id1 (ZERO_PALETTE for a loose palette.lmp, ZERO_PAK0 for the PAK it is in).
PAK0_PATH = os.environ.get("ZERO_PAK0", r"C:\Quake Zero\id1\PAK0.PAK")
PALETTE_PATH = os.environ.get("ZERO_PALETTE", r"C:\Quake Zero\id1\gfx\palette.lmp")


# ============================================================================
# Quake Palette & PNG Writer (256x128 Soldier Texture Atlas)
# ============================================================================

def load_quake_palette(palette_path: str):
    if os.path.isfile(palette_path):
        with open(palette_path, "rb") as f:
            raw = f.read(768)
    else:
        with open(PAK0_PATH, "rb") as f:
            magic, dir_offset, dir_len = struct.unpack("<4sii", f.read(12))
            if magic != b"PACK":
                raise RuntimeError(f"Invalid PAK0 magic: {magic}")
            f.seek(dir_offset)
            raw = None
            for _ in range(dir_len // 64):
                raw_name, offset, length = struct.unpack("<56sii", f.read(64))
                name = raw_name.split(b"\x00", 1)[0].decode("ascii", errors="ignore")
                if name.lower() == "gfx/palette.lmp":
                    f.seek(offset)
                    raw = f.read(768)
                    break
            if raw is None:
                raise RuntimeError("gfx/palette.lmp not found in PAK0.PAK")
    if len(raw) != 768:
        raise RuntimeError(f"Invalid palette.lmp size: {len(raw)}")
    return [(raw[i * 3], raw[i * 3 + 1], raw[i * 3 + 2]) for i in range(256)]


def find_nearest_palette_rgb(palette, r, g, b):
    best_c = palette[0]
    best_d = 10**9
    # Avoid index 255 (transparent pink in Quake)
    for idx in range(255):
        pr, pg, pb = palette[idx]
        d = (pr - r) ** 2 + (pg - g) ** 2 + (pb - b) ** 2
        if d < best_d:
            best_d = d
            best_c = (pr, pg, pb)
    return best_c


def write_png_rgba(filepath: str, width: int, height: int, rgba_bytes: bytes):
    """Writes an 8-bit RGBA PNG file using only standard library struct + zlib."""
    def png_chunk(chunk_type: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(chunk_type + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + chunk_type + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    raw_rows = bytearray()
    stride = width * 4
    for y in range(height):
        raw_rows.append(0)  # Filter type 0 (None)
        row_start = y * stride
        raw_rows.extend(rgba_bytes[row_start:row_start + stride])
    idat = zlib.compress(bytes(raw_rows), 9)

    with open(filepath, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(png_chunk(b"IHDR", ihdr))
        f.write(png_chunk(b"IDAT", idat))
        f.write(png_chunk(b"IEND", b""))


def generate_soldier_texture(filepath: str, width: int = 256, height: int = 128):
    """
    Generates a 256x128 pixel-art soldier texture strictly snapped to the Quake palette.
    8 UV tiles arranged in a 4x2 grid (each tile is 64x64):
      Row 0 (top, v=0.5..1.0):
        Col 0 (u=0.00..0.25): Chest / Torso olive drab armor + harness straps
        Col 1 (u=0.25..0.50): Camo trousers / sleeves fabric (woodland olive/brown/khaki)
        Col 2 (u=0.50..0.75): Skin / Face / Bandana / Hair
        Col 3 (u=0.75..1.00): Combat Helmet (olive steel + dark rim + goggles/visor)
      Row 1 (bottom, v=0.0..0.5):
        Col 0 (u=0.00..0.25): Dark leather boots, gloves, belt & pouches
        Col 1 (u=0.25..0.50): Backpack & tactical webbing
        Col 2 (u=0.50..0.75): Assault rifle gunmetal + wood stock + vents
        Col 3 (u=0.75..1.00): Knee/elbow pads & metallic badges
    """
    palette = load_quake_palette(PALETTE_PATH)
    q = lambda r, g, b: find_nearest_palette_rgb(palette, r, g, b)

    # Pre-snap palette shades
    armor_base = q(76, 86, 56)
    armor_hi   = q(102, 114, 76)
    armor_lo   = q(48, 56, 36)
    strap_col  = q(42, 38, 32)
    buckle_col = q(140, 132, 110)

    camo_1 = q(72, 80, 52)
    camo_2 = q(96, 82, 56)
    camo_3 = q(46, 52, 34)
    camo_4 = q(116, 104, 74)

    skin_base = q(188, 142, 108)
    skin_hi   = q(212, 166, 130)
    skin_lo   = q(148, 104, 76)
    hair_col  = q(48, 36, 26)
    bandana_c = q(118, 42, 36)
    eye_dark  = q(28, 24, 22)

    helm_base = q(64, 74, 48)
    helm_hi   = q(92, 104, 70)
    helm_lo   = q(40, 46, 30)
    visor_col = q(36, 44, 52)

    boot_base = q(38, 34, 30)
    boot_hi   = q(62, 56, 50)
    boot_lo   = q(22, 18, 16)
    pouch_col = q(82, 68, 46)

    pack_base = q(86, 76, 54)
    pack_hi   = q(110, 98, 72)
    pack_lo   = q(56, 48, 34)

    gun_metal = q(52, 54, 58)
    gun_hi    = q(88, 92, 98)
    gun_lo    = q(28, 30, 34)
    gun_wood  = q(104, 64, 38)

    pad_base  = q(54, 58, 46)
    pad_hi    = q(78, 84, 68)
    pad_lo    = q(34, 36, 28)

    buf = bytearray(width * height * 4)

    for y in range(height):
        row_idx = y // 64      # 0 = top half, 1 = bottom half
        ly = y % 64
        for x in range(width):
            col_idx = x // 64  # 0..3
            lx = x % 64

            # Subtle pixel-art dither pattern
            dither = ((x * 7 + y * 13) ^ (x >> 1)) & 7

            if row_idx == 0 and col_idx == 0:
                # Tile (0,0): Olive Drab Chest Armor
                c = armor_base
                if ly < 5 or ly > 58 or lx < 5 or lx > 58:
                    c = armor_lo
                elif ly in (6, 7) or lx in (6, 7):
                    c = armor_hi
                # Vertical harness straps
                if lx in range(14, 20) or lx in range(44, 50):
                    c = strap_col
                    if ly in (22, 23, 42, 43):
                        c = buckle_col
                # Chest plate panel lines
                elif ly in (28, 29, 46, 47) and 10 <= lx <= 54:
                    c = armor_lo
                elif dither == 0:
                    c = armor_hi
                elif dither == 7:
                    c = armor_lo

            elif row_idx == 0 and col_idx == 1:
                # Tile (0,1): Woodland Camo Fabric
                blob = ((lx // 6) * 19 + (ly // 6) * 31 + ((lx + ly) // 8) * 7) % 11
                if blob in (0, 1, 2):
                    c = camo_1
                elif blob in (3, 4, 5):
                    c = camo_2
                elif blob in (6, 7, 8):
                    c = camo_3
                else:
                    c = camo_4
                if (lx + ly) % 4 == 0 and blob % 2 == 0:
                    c = camo_3

            elif row_idx == 0 and col_idx == 2:
                # Tile (0,2): Skin / Face / Bandana
                if ly < 14:
                    c = hair_col if (lx + ly) % 3 != 0 else skin_lo
                elif 14 <= ly < 22:
                    c = bandana_c
                else:
                    c = skin_base
                    if dither == 0:
                        c = skin_hi
                    elif dither == 7:
                        c = skin_lo
                    # Eyes & brow
                    if 26 <= ly <= 30 and (18 <= lx <= 25 or 38 <= lx <= 45):
                        c = eye_dark
                    # Nose / mouth shadow
                    elif 34 <= ly <= 42 and 29 <= lx <= 34:
                        c = skin_lo
                    elif 47 <= ly <= 49 and 24 <= lx <= 39:
                        c = skin_lo

            elif row_idx == 0 and col_idx == 3:
                # Tile (0,3): Combat Helmet
                c = helm_base
                if ly > 50:
                    c = visor_col if 12 <= lx <= 52 else helm_lo
                elif ly in (47, 48, 49):
                    c = helm_hi
                elif (lx // 8 + ly // 8) % 3 == 0:
                    c = helm_lo
                elif dither == 1:
                    c = helm_hi

            elif row_idx == 1 and col_idx == 0:
                # Tile (1,0): Boots, Gloves & Belt Pouches
                if ly < 24:
                    c = pouch_col if (lx % 16) in range(3, 13) else strap_col
                else:
                    c = boot_base
                    if ly % 8 == 0 and 20 <= lx <= 44:
                        c = boot_hi  # Boot laces
                    elif dither == 0:
                        c = boot_hi
                    elif dither == 7:
                        c = boot_lo

            elif row_idx == 1 and col_idx == 1:
                # Tile (1,1): Backpack & Webbing
                c = pack_base
                if lx < 6 or lx > 57 or ly < 6 or ly > 57:
                    c = pack_lo
                elif ly in (18, 19, 38, 39):
                    c = strap_col
                elif lx in (20, 21, 42, 43) and 15 <= ly <= 50:
                    c = buckle_col if ly in (26, 27) else strap_col
                elif dither == 0:
                    c = pack_hi

            elif row_idx == 1 and col_idx == 2:
                # Tile (1,2): Assault Rifle Gunmetal + Wood
                if ly > 44:
                    c = gun_wood
                else:
                    c = gun_metal
                    if ly in (14, 15, 28, 29) and lx % 6 in (2, 3, 4):
                        c = gun_lo  # Barrel cooling vents
                    elif ly in (8, 9, 34, 35):
                        c = gun_hi
                    elif dither == 7:
                        c = gun_lo

            else:
                # Tile (1,3): Knee / Elbow Pads
                c = pad_base
                if 12 <= lx <= 51 and 12 <= ly <= 51:
                    c = pad_hi if (lx in (14, 49) or ly in (14, 49)) else strap_col
                elif dither == 0:
                    c = pad_hi
                elif dither == 7:
                    c = pad_lo

            idx = (y * width + x) * 4
            buf[idx + 0] = c[0]
            buf[idx + 1] = c[1]
            buf[idx + 2] = c[2]
            buf[idx + 3] = 255

    write_png_rgba(filepath, width, height, bytes(buf))


def uv_for_tile(col: int, row_from_top: int, u_local: float, v_local: float):
    """Maps local (0..1, 0..1) into the 4x2 UV tile grid (Blender V=0 is bottom)."""
    u0 = col * 0.25 + 0.015
    u1 = (col + 1) * 0.25 - 0.015
    # PNG y=0 is top, Blender v=1 is top
    v_top = 1.0 - row_from_top * 0.5 - 0.02
    v_bot = 1.0 - (row_from_top + 1) * 0.5 + 0.02
    return (u0 + u_local * (u1 - u0), v_bot + v_local * (v_top - v_bot))


# ============================================================================
# Scene & Armature Setup (26 Bones + 15 Ragdoll Definitions)
# ============================================================================

def clear_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def set_ragdoll_props(eb, shape: str, radius: float, length: float, mass: float, swing: float, twist_min: float, twist_max: float):
    eb["zr_shape"] = shape
    eb["zr_radius"] = float(radius)
    eb["zr_length"] = float(length)
    eb["zr_mass"] = float(mass)
    eb["zr_swing"] = float(swing)
    eb["zr_twist_min"] = float(twist_min)
    eb["zr_twist_max"] = float(twist_max)


def create_soldier_armature():
    """
    Creates the 26-bone humanoid SoldierArmature in Blender.
    Character faces -Y in Blender (which exports to +X forward in Quake).
    Total height: ~56 units (feet at Z=0, top of helmet at Z=56).
    """
    arm_data = bpy.data.armatures.new("SoldierArmatureData")
    arm_obj = bpy.data.objects.new("SoldierArmature", arm_data)
    bpy.context.collection.objects.link(arm_obj)
    bpy.context.view_layer.objects.active = arm_obj
    bpy.ops.object.mode_set(mode="EDIT")

    eb = arm_data.edit_bones

    def add_bone(name, head, tail, parent_name=None):
        b = eb.new(name)
        b.head = Vector(head)
        b.tail = Vector(tail)
        b.roll = 0.0
        if parent_name:
            b.parent = eb[parent_name]
            b.use_connect = False
        return b

    # 1. Core Torso & Head (7 bones including backpack)
    b_pelvis   = add_bone("pelvis",   (0.0, 0.0, 28.0), (0.0, 0.0, 32.0), None)
    b_spine    = add_bone("spine",    (0.0, 0.0, 32.0), (0.0, 0.0, 36.5), "pelvis")
    b_spine1   = add_bone("spine1",   (0.0, 0.0, 36.5), (0.0, 0.0, 41.0), "spine")
    b_spine2   = add_bone("spine2",   (0.0, 0.0, 41.0), (0.0, 0.0, 46.0), "spine1")
    b_neck     = add_bone("neck",     (0.0, 0.0, 46.0), (0.0, 0.0, 48.5), "spine2")
    b_head     = add_bone("head",     (0.0, 0.0, 48.5), (0.0, 0.0, 55.0), "neck")
    b_backpack = add_bone("backpack", (0.0, 3.8, 39.0), (0.0, 6.8, 44.5), "spine2")

    # 2. Left Arm (-X in Blender, 5 bones)
    b_clav_l = add_bone("clavicle_l", (-1.8,  0.0, 44.5), (-6.2,  0.0, 44.5), "spine2")
    b_uarm_l = add_bone("upperarm_l", (-6.2,  0.0, 44.5), (-6.8, -1.2, 36.0), "clavicle_l")
    b_farm_l = add_bone("forearm_l",  (-6.8, -1.2, 36.0), (-4.2, -7.2, 31.5), "upperarm_l")
    b_hand_l = add_bone("hand_l",     (-4.2, -7.2, 31.5), (-2.5, -10.0, 30.8), "forearm_l")
    b_thmb_l = add_bone("thumb_l",    (-3.2, -8.2, 31.5), (-2.0, -9.2, 32.3), "hand_l")

    # 3. Right Arm (+X in Blender, 6 bones including weapon_r)
    b_clav_r = add_bone("clavicle_r", ( 1.8,  0.0, 44.5), ( 6.2,  0.0, 44.5), "spine2")
    b_uarm_r = add_bone("upperarm_r", ( 6.2,  0.0, 44.5), ( 6.6, -0.8, 36.0), "clavicle_r")
    b_farm_r = add_bone("forearm_r",  ( 6.6, -0.8, 36.0), ( 4.4, -6.2, 31.0), "upperarm_r")
    b_hand_r = add_bone("hand_r",     ( 4.4, -6.2, 31.0), ( 3.8, -9.0, 30.2), "forearm_r")
    b_thmb_r = add_bone("thumb_r",    ( 3.6, -7.2, 31.0), ( 2.6, -8.4, 31.8), "hand_r")
    b_weap_r = add_bone("weapon_r",   ( 3.8, -6.5, 30.2), ( 3.8, -19.5, 30.2), "hand_r")

    # 4. Left Leg (-X in Blender, 4 bones)
    b_thig_l = add_bone("thigh_l", (-3.3,  0.0, 28.0), (-3.5, -0.4, 15.0), "pelvis")
    b_calf_l = add_bone("calf_l",  (-3.5, -0.4, 15.0), (-3.5,  0.4,  3.2), "thigh_l")
    b_foot_l = add_bone("foot_l",  (-3.5,  0.4,  3.2), (-3.5, -4.2,  1.2), "calf_l")
    b_toe_l  = add_bone("toe_l",   (-3.5, -4.2,  1.2), (-3.5, -6.8,  1.0), "foot_l")

    # 5. Right Leg (+X in Blender, 4 bones)
    b_thig_r = add_bone("thigh_r", ( 3.3,  0.0, 28.0), ( 3.5, -0.4, 15.0), "pelvis")
    b_calf_r = add_bone("calf_r",  ( 3.5, -0.4, 15.0), ( 3.5,  0.4,  3.2), "thigh_r")
    b_foot_r = add_bone("foot_r",  ( 3.5,  0.4,  3.2), ( 3.5, -4.2,  1.2), "calf_r")
    b_toe_r  = add_bone("toe_r",   ( 3.5, -4.2,  1.2), ( 3.5, -6.8,  1.0), "foot_r")

    bpy.ops.object.mode_set(mode="OBJECT")

    # Assign 15 Ragdoll Definitions on Armature Data Bones (Total Mass = 75.0 kg)
    bones = arm_data.bones
    set_ragdoll_props(bones["pelvis"],     "capsule", 3.80, 3.50, 12.0,  0.0,   0.0,   0.0)
    set_ragdoll_props(bones["spine2"],     "capsule", 4.40, 7.50, 24.0, 30.0, -25.0,  25.0)
    set_ragdoll_props(bones["head"],       "capsule", 2.90, 2.60,  5.0, 40.0, -50.0,  50.0)
    set_ragdoll_props(bones["upperarm_l"], "capsule", 1.75, 6.00,  2.2, 80.0, -45.0,  60.0)
    set_ragdoll_props(bones["upperarm_r"], "capsule", 1.75, 6.00,  2.2, 80.0, -45.0,  60.0)
    set_ragdoll_props(bones["forearm_l"],  "capsule", 1.50, 5.50,  1.3,  5.0,   0.0, 145.0)
    set_ragdoll_props(bones["forearm_r"],  "capsule", 1.50, 5.50,  1.3,  5.0,   0.0, 145.0)
    set_ragdoll_props(bones["hand_l"],     "capsule", 1.25, 2.00,  0.6, 35.0, -25.0,  25.0)
    set_ragdoll_props(bones["hand_r"],     "capsule", 1.25, 2.00,  0.6, 35.0, -25.0,  25.0)
    set_ragdoll_props(bones["thigh_l"],    "capsule", 2.55, 8.00,  7.8, 65.0, -30.0,  35.0)
    set_ragdoll_props(bones["thigh_r"],    "capsule", 2.55, 8.00,  7.8, 65.0, -30.0,  35.0)
    set_ragdoll_props(bones["calf_l"],     "capsule", 2.05, 7.50,  3.9,  5.0,   0.0, 140.0)
    set_ragdoll_props(bones["calf_r"],     "capsule", 2.05, 7.50,  3.9,  5.0,   0.0, 140.0)
    set_ragdoll_props(bones["foot_l"],     "box",     1.60, 3.60,  1.2, 30.0, -20.0,  35.0)
    set_ragdoll_props(bones["foot_r"],     "box",     1.60, 3.60,  1.2, 30.0, -20.0,  35.0)

    # Controllers & Bodygroup metadata on Armature Object
    arm_obj["controller_0"] = "neck yaw -60 60"
    arm_obj["controller_1"] = "spine pitch -30 30"
    arm_obj["bodygroup_head"] = "head_bare head_helmet"

    return arm_obj


# ============================================================================
# Procedural Low-Poly Mesh Builder (soldier_body, head_bare, head_helmet)
# ============================================================================

def add_lofted_tube(
    bm, uv_layer, rings, weights_per_ring, tile_col, tile_row,
    cap_start=True, cap_end=True
):
    """
    Adds a multi-ring polygonal tube to bmesh `bm`.
    `rings`: list of rings, where each ring is a list of N 3D Vector points (all rings same N).
    `weights_per_ring`: list of dicts `{bone_name: weight}` for each ring.
    Returns list of `(BMVert, weight_dict)` pairs created.
    """
    created = []
    ring_verts = []
    num_rings = len(rings)
    n_sides = len(rings[0])

    for r_idx, pts in enumerate(rings):
        v_coord = r_idx / max(1, num_rings - 1)
        w_dict = weights_per_ring[r_idx]
        r_v = []
        for s_idx, pt in enumerate(pts):
            mv = bm.verts.new(pt)
            r_v.append(mv)
            created.append((mv, w_dict))
        ring_verts.append(r_v)

    for r_idx in range(num_rings - 1):
        v0 = r_idx / (num_rings - 1)
        v1 = (r_idx + 1) / (num_rings - 1)
        ra = ring_verts[r_idx]
        rb = ring_verts[r_idx + 1]
        for s_idx in range(n_sides):
            s_next = (s_idx + 1) % n_sides
            u0 = s_idx / n_sides
            u1 = (s_idx + 1) / n_sides
            f = bm.faces.new((ra[s_idx], ra[s_next], rb[s_next], rb[s_idx]))
            uvs = [
                uv_for_tile(tile_col, tile_row, u0, v0),
                uv_for_tile(tile_col, tile_row, u1, v0),
                uv_for_tile(tile_col, tile_row, u1, v1),
                uv_for_tile(tile_col, tile_row, u0, v1),
            ]
            for loop, uv in zip(f.loops, uvs):
                loop[uv_layer].uv = uv

    if cap_start:
        pts0 = rings[0]
        center0 = sum(pts0, Vector((0.0, 0.0, 0.0))) / len(pts0)
        cv0 = bm.verts.new(center0)
        created.append((cv0, weights_per_ring[0]))
        ra = ring_verts[0]
        for s_idx in range(n_sides):
            s_next = (s_idx + 1) % n_sides
            f = bm.faces.new((cv0, ra[s_next], ra[s_idx]))
            for loop in f.loops:
                loop[uv_layer].uv = uv_for_tile(tile_col, tile_row, 0.5, 0.2)

    if cap_end:
        pts1 = rings[-1]
        center1 = sum(pts1, Vector((0.0, 0.0, 0.0))) / len(pts1)
        cv1 = bm.verts.new(center1)
        created.append((cv1, weights_per_ring[-1]))
        rb = ring_verts[-1]
        for s_idx in range(n_sides):
            s_next = (s_idx + 1) % n_sides
            f = bm.faces.new((cv1, rb[s_idx], rb[s_next]))
            for loop in f.loops:
                loop[uv_layer].uv = uv_for_tile(tile_col, tile_row, 0.5, 0.8)

    return created


def ellipse_ring_z(cx, cy, z, rx, ry, n_sides=8):
    pts = []
    for i in range(n_sides):
        ang = 2.0 * math.pi * i / n_sides
        pts.append(Vector((cx + rx * math.cos(ang), cy + ry * math.sin(ang), z)))
    return pts


def oriented_ring(center: Vector, tangent: Vector, rx: float, ry: float, n_sides=8):
    t = tangent.normalized()
    up = Vector((0.0, 0.0, 1.0)) if abs(t.z) < 0.9 else Vector((1.0, 0.0, 0.0))
    b1 = t.cross(up).normalized()
    b2 = t.cross(b1).normalized()
    pts = []
    for i in range(n_sides):
        ang = 2.0 * math.pi * i / n_sides
        pts.append(center + b1 * (rx * math.cos(ang)) + b2 * (ry * math.sin(ang)))
    return pts


def finalize_skinned_mesh(name: str, bm, vert_weights: list, arm_obj, mat, mesh_order: int):
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh_data = bpy.data.meshes.new(name + "Mesh")
    bm.to_mesh(mesh_data)
    bm.free()

    obj = bpy.data.objects.new(name, mesh_data)
    obj["mesh_order"] = int(mesh_order)
    bpy.context.collection.objects.link(obj)
    obj.parent = arm_obj
    mod = obj.modifiers.new(name="Armature", type="ARMATURE")
    mod.object = arm_obj
    obj.data.materials.append(mat)

    # Create all vertex groups matching bone names
    for b in arm_obj.data.bones:
        obj.vertex_groups.new(name=b.name)

    for v_idx, (_, w_dict) in enumerate(vert_weights):
        for b_name, w_val in w_dict.items():
            if w_val > 0.0:
                obj.vertex_groups[b_name].add([v_idx], float(w_val), "REPLACE")

    return obj


def build_soldier_meshes(arm_obj, tex_path: str):
    # Create shared material with soldier.png texture
    mat = bpy.data.materials.new(name="soldier")
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Roughness"].default_value = 0.85
        if "Specular IOR Level" in bsdf.inputs:
            bsdf.inputs["Specular IOR Level"].default_value = 0.15
    tex_node = mat.node_tree.nodes.new("ShaderNodeTexImage")
    img = bpy.data.images.load(tex_path)
    tex_node.image = img
    tex_node.interpolation = "Closest"
    if bsdf:
        mat.node_tree.links.new(bsdf.inputs["Base Color"], tex_node.outputs["Color"])

    # ------------------------------------------------------------------------
    # 1. Mesh 0: soldier_body
    # ------------------------------------------------------------------------
    bm_body = bmesh.new()
    uv_body = bm_body.loops.layers.uv.new("UVMap")
    vw_body = []

    # Torso (pelvis -> spine -> spine1 -> spine2 -> neck base), 10-sided loft
    torso_rings = [
        ellipse_ring_z(0.0, -0.2, 26.2, 4.4, 3.0, 10),
        ellipse_ring_z(0.0, -0.2, 29.5, 4.7, 3.2, 10),
        ellipse_ring_z(0.0, -0.3, 33.0, 4.3, 3.0, 10),
        ellipse_ring_z(0.0, -0.4, 37.0, 4.8, 3.4, 10),
        ellipse_ring_z(0.0, -0.5, 41.5, 5.5, 3.8, 10),
        ellipse_ring_z(0.0, -0.3, 45.2, 5.1, 3.3, 10),
        ellipse_ring_z(0.0,  0.0, 46.5, 2.6, 2.3, 10),
    ]
    torso_weights = [
        {"pelvis": 1.0},
        {"pelvis": 0.75, "spine": 0.25},
        {"pelvis": 0.20, "spine": 0.80},
        {"spine": 0.35, "spine1": 0.65},
        {"spine1": 0.35, "spine2": 0.65},
        {"spine2": 0.90, "clavicle_l": 0.05, "clavicle_r": 0.05},
        {"spine2": 0.55, "neck": 0.45},
    ]
    vw_body.extend(add_lofted_tube(bm_body, uv_body, torso_rings, torso_weights, 0, 0, cap_start=True, cap_end=True))

    # Belt Pouches (left & right hip pouches weighted to pelvis)
    for side_s in (-1.0, 1.0):
        px = side_s * 4.6
        pouch_rings = [
            ellipse_ring_z(px, -1.8, 27.2, 1.1, 1.6, 6),
            ellipse_ring_z(px, -1.8, 30.6, 1.1, 1.6, 6),
        ]
        vw_body.extend(add_lofted_tube(bm_body, uv_body, pouch_rings, [{"pelvis": 1.0}, {"pelvis": 1.0}], 0, 1))

    # Tactical Backpack (weighted to backpack & spine2)
    bp_rings = [
        ellipse_ring_z(0.0, 4.8, 36.2, 3.6, 2.2, 8),
        ellipse_ring_z(0.0, 5.2, 40.5, 3.8, 2.5, 8),
        ellipse_ring_z(0.0, 4.9, 44.8, 3.4, 2.1, 8),
    ]
    bp_weights = [
        {"spine1": 0.3, "backpack": 0.7},
        {"backpack": 1.0},
        {"spine2": 0.25, "backpack": 0.75},
    ]
    vw_body.extend(add_lofted_tube(bm_body, uv_body, bp_rings, bp_weights, 1, 1))

    # Legs (Left = -1, Right = +1): thigh, knee pad, calf, boot, toe
    for side_tag, sx in (("l", -1.0), ("r", 1.0)):
        thigh_b = f"thigh_{side_tag}"
        calf_b  = f"calf_{side_tag}"
        foot_b  = f"foot_{side_tag}"
        toe_b   = f"toe_{side_tag}"

        leg_rings = [
            ellipse_ring_z(sx * 3.3,  0.0, 28.2, 2.75, 2.75, 8),
            ellipse_ring_z(sx * 3.4, -0.2, 22.0, 2.55, 2.55, 8),
            ellipse_ring_z(sx * 3.5, -0.4, 15.6, 2.20, 2.25, 8),
            ellipse_ring_z(sx * 3.5, -0.3, 14.2, 2.25, 2.35, 8),
            ellipse_ring_z(sx * 3.5,  0.1,  9.5, 2.15, 2.15, 8),
            ellipse_ring_z(sx * 3.5,  0.3,  4.0, 1.75, 1.85, 8),
        ]
        leg_weights = [
            {"pelvis": 0.35, thigh_b: 0.65},
            {thigh_b: 1.0},
            {thigh_b: 0.65, calf_b: 0.35},
            {thigh_b: 0.30, calf_b: 0.70},
            {calf_b: 1.0},
            {calf_b: 0.75, foot_b: 0.25},
        ]
        vw_body.extend(add_lofted_tube(bm_body, uv_body, leg_rings, leg_weights, 1, 0))

        # Boot + Toe (oriented from heel to toe along -Y)
        boot_rings = [
            oriented_ring(Vector((sx * 3.5,  1.6, 2.1)), Vector((0.0, -1.0, 0.0)), 1.75, 2.0, 8),
            oriented_ring(Vector((sx * 3.5, -1.5, 1.8)), Vector((0.0, -1.0, 0.0)), 1.80, 1.8, 8),
            oriented_ring(Vector((sx * 3.5, -4.4, 1.4)), Vector((0.0, -1.0, 0.0)), 1.75, 1.4, 8),
            oriented_ring(Vector((sx * 3.5, -6.9, 1.2)), Vector((0.0, -1.0, 0.0)), 1.45, 1.1, 8),
        ]
        boot_weights = [
            {calf_b: 0.25, foot_b: 0.75},
            {foot_b: 1.0},
            {foot_b: 0.50, toe_b: 0.50},
            {toe_b: 1.0},
        ]
        vw_body.extend(add_lofted_tube(bm_body, uv_body, boot_rings, boot_weights, 0, 1))

    # Left Arm (clavicle_l -> upperarm_l -> forearm_l -> hand_l + thumb_l)
    l_arm_pts = [
        (Vector((-3.8,  0.0, 44.5)), Vector((-1.0,  0.0, -0.3)), 2.1, 2.1, {"spine2": 0.25, "clavicle_l": 0.75}),
        (Vector((-6.2,  0.0, 44.2)), Vector((-0.2, -0.2, -1.0)), 2.05, 2.05, {"clavicle_l": 0.35, "upperarm_l": 0.65}),
        (Vector((-6.5, -0.6, 40.0)), Vector((-0.1, -0.2, -1.0)), 1.85, 1.85, {"upperarm_l": 1.0}),
        (Vector((-6.8, -1.2, 36.0)), Vector(( 0.3, -0.7, -0.7)), 1.70, 1.70, {"upperarm_l": 0.50, "forearm_l": 0.50}),
        (Vector((-5.5, -4.2, 33.7)), Vector(( 0.4, -0.8, -0.5)), 1.60, 1.60, {"forearm_l": 1.0}),
        (Vector((-4.2, -7.2, 31.5)), Vector(( 0.5, -0.8, -0.2)), 1.35, 1.35, {"forearm_l": 0.40, "hand_l": 0.60}),
        (Vector((-2.5, -10.0, 30.8)), Vector((0.5, -0.8, -0.2)), 1.20, 0.95, {"hand_l": 1.0}),
    ]
    vw_body.extend(add_lofted_tube(
        bm_body, uv_body,
        [oriented_ring(p, t, rx, ry, 8) for p, t, rx, ry, _ in l_arm_pts],
        [w for _, _, _, _, w in l_arm_pts],
        1, 0
    ))

    # Left Thumb
    l_thumb_rings = [
        oriented_ring(Vector((-3.2, -8.2, 31.5)), Vector((1.0, -1.0, 0.6)), 0.55, 0.55, 6),
        oriented_ring(Vector((-2.0, -9.2, 32.3)), Vector((1.0, -1.0, 0.6)), 0.45, 0.45, 6),
    ]
    vw_body.extend(add_lofted_tube(
        bm_body, uv_body, l_thumb_rings,
        [{"hand_l": 0.3, "thumb_l": 0.7}, {"thumb_l": 1.0}], 0, 1
    ))

    # Right Arm (clavicle_r -> upperarm_r -> forearm_r -> hand_r + thumb_r)
    r_arm_pts = [
        (Vector((3.8,  0.0, 44.5)), Vector(( 1.0,  0.0, -0.3)), 2.1, 2.1, {"spine2": 0.25, "clavicle_r": 0.75}),
        (Vector((6.2,  0.0, 44.2)), Vector(( 0.2, -0.2, -1.0)), 2.05, 2.05, {"clavicle_r": 0.35, "upperarm_r": 0.65}),
        (Vector((6.4, -0.4, 40.0)), Vector(( 0.1, -0.2, -1.0)), 1.85, 1.85, {"upperarm_r": 1.0}),
        (Vector((6.6, -0.8, 36.0)), Vector((-0.3, -0.7, -0.7)), 1.70, 1.70, {"upperarm_r": 0.50, "forearm_r": 0.50}),
        (Vector((5.5, -3.5, 33.5)), Vector((-0.4, -0.8, -0.5)), 1.60, 1.60, {"forearm_r": 1.0}),
        (Vector((4.4, -6.2, 31.0)), Vector((-0.2, -0.9, -0.2)), 1.35, 1.35, {"forearm_r": 0.40, "hand_r": 0.60}),
        (Vector((3.8, -9.0, 30.2)), Vector((-0.2, -0.9, -0.2)), 1.20, 0.95, {"hand_r": 1.0}),
    ]
    vw_body.extend(add_lofted_tube(
        bm_body, uv_body,
        [oriented_ring(p, t, rx, ry, 8) for p, t, rx, ry, _ in r_arm_pts],
        [w for _, _, _, _, w in r_arm_pts],
        1, 0
    ))

    # Right Thumb
    r_thumb_rings = [
        oriented_ring(Vector((3.6, -7.2, 31.0)), Vector((-1.0, -1.0, 0.6)), 0.55, 0.55, 6),
        oriented_ring(Vector((2.6, -8.4, 31.8)), Vector((-1.0, -1.0, 0.6)), 0.45, 0.45, 6),
    ]
    vw_body.extend(add_lofted_tube(
        bm_body, uv_body, r_thumb_rings,
        [{"hand_r": 0.3, "thumb_r": 0.7}, {"thumb_r": 1.0}], 0, 1
    ))

    # Assault Rifle (weighted to weapon_r & hand_r, pointing forward along -Y in Blender -> +X in Quake)
    rifle_pts = [
        (Vector((4.2,  -3.5, 29.2)), 0.75, 1.45, {"weapon_r": 1.0}),
        (Vector((3.8,  -6.8, 29.8)), 0.85, 1.30, {"weapon_r": 0.85, "hand_r": 0.15}),
        (Vector((2.2, -11.5, 30.0)), 0.95, 1.35, {"weapon_r": 0.90, "hand_l": 0.10}),
        (Vector((3.0, -15.5, 30.0)), 0.65, 0.85, {"weapon_r": 1.0}),
        (Vector((3.8, -19.5, 29.8)), 0.40, 0.40, {"weapon_r": 1.0}),
    ]
    vw_body.extend(add_lofted_tube(
        bm_body, uv_body,
        [oriented_ring(p, Vector((0.0, -1.0, 0.0)), rx, ry, 6) for p, rx, ry, _ in rifle_pts],
        [w for _, _, _, w in rifle_pts],
        2, 1
    ))

    body_obj = finalize_skinned_mesh("soldier_body", bm_body, vw_body, arm_obj, mat, mesh_order=0)

    # ------------------------------------------------------------------------
    # 2. Mesh 1: head_bare (Bodygroup 0: Bare head with bandana & crew cut)
    # ------------------------------------------------------------------------
    bm_bare = bmesh.new()
    uv_bare = bm_bare.loops.layers.uv.new("UVMap")
    vw_bare = []

    bare_rings = [
        ellipse_ring_z(0.0,  0.0, 46.0, 2.2, 2.1, 8),
        ellipse_ring_z(0.0, -0.2, 48.2, 2.5, 2.5, 8),
        ellipse_ring_z(0.0, -0.5, 50.2, 2.9, 3.1, 8),
        ellipse_ring_z(0.0, -0.6, 52.4, 3.0, 3.2, 8),
        ellipse_ring_z(0.0, -0.3, 54.4, 2.6, 2.8, 8),
        ellipse_ring_z(0.0,  0.0, 55.4, 1.6, 1.8, 8),
    ]
    bare_weights = [
        {"spine2": 0.25, "neck": 0.75},
        {"neck": 0.50, "head": 0.50},
        {"head": 1.0},
        {"head": 1.0},
        {"head": 1.0},
        {"head": 1.0},
    ]
    vw_bare.extend(add_lofted_tube(bm_bare, uv_bare, bare_rings, bare_weights, 2, 0))
    bare_obj = finalize_skinned_mesh("head_bare", bm_bare, vw_bare, arm_obj, mat, mesh_order=1)

    # ------------------------------------------------------------------------
    # 3. Mesh 2: head_helmet (Bodygroup 1: Face + Tactical Steel Helmet)
    # ------------------------------------------------------------------------
    bm_helm = bmesh.new()
    uv_helm = bm_helm.loops.layers.uv.new("UVMap")
    vw_helm = []

    # Lower head / face
    face_rings = [
        ellipse_ring_z(0.0,  0.0, 46.0, 2.2, 2.1, 8),
        ellipse_ring_z(0.0, -0.2, 48.2, 2.5, 2.5, 8),
        ellipse_ring_z(0.0, -0.5, 50.2, 2.9, 3.1, 8),
        ellipse_ring_z(0.0, -0.5, 51.8, 2.9, 3.1, 8),
    ]
    face_weights = [
        {"spine2": 0.25, "neck": 0.75},
        {"neck": 0.50, "head": 0.50},
        {"head": 1.0},
        {"head": 1.0},
    ]
    vw_helm.extend(add_lofted_tube(bm_helm, uv_helm, face_rings, face_weights, 2, 0, cap_start=True, cap_end=False))

    # Combat Helmet dome & flared rim
    shell_rings = [
        ellipse_ring_z(0.0, -0.4, 51.2, 3.55, 3.75, 10),
        ellipse_ring_z(0.0, -0.3, 53.0, 3.65, 3.80, 10),
        ellipse_ring_z(0.0, -0.1, 54.8, 3.20, 3.35, 10),
        ellipse_ring_z(0.0,  0.0, 56.0, 2.00, 2.10, 10),
    ]
    shell_weights = [{"head": 1.0} for _ in shell_rings]
    vw_helm.extend(add_lofted_tube(bm_helm, uv_helm, shell_rings, shell_weights, 3, 0, cap_start=True, cap_end=True))

    helm_obj = finalize_skinned_mesh("head_helmet", bm_helm, vw_helm, arm_obj, mat, mesh_order=2)

    return [body_obj, bare_obj, helm_obj], mat


# ============================================================================
# Attachments (muzzle, eyes) & Hitboxes (Groups 1..7)
# ============================================================================

def add_attachments_and_hitboxes(arm_obj):
    bpy.context.view_layer.update()

    def add_bone_empty(name, bone_name, world_head, world_tail, world_loc, half_extents=None):
        emp = bpy.data.objects.new(name, None)
        bpy.context.collection.objects.link(emp)
        emp.parent = arm_obj
        emp.parent_type = "BONE"
        emp.parent_bone = bone_name
        bpy.context.view_layer.update()
        if half_extents is not None:
            emp.empty_display_type = "CUBE"
            emp.empty_display_size = 1.0
            emp.matrix_world = (
                Matrix.Translation(Vector(world_loc))
                @ Matrix.Diagonal(Vector((half_extents[0], half_extents[1], half_extents[2], 1.0)))
            )
        else:
            emp.empty_display_type = "PLAIN_AXES"
            emp.empty_display_size = 1.5
            emp.matrix_world = Matrix.Translation(Vector(world_loc))
        bpy.context.view_layer.update()
        return emp

    # Attachments (Both forward in -Y in Blender -> +X > 0 in Quake)
    # 1. muzzle on hand_r (tip of rifle barrel at y = -19.5 -> Quake +X = +19.5)
    add_bone_empty("att_muzzle", "hand_r", (4.4, -6.2, 31.0), (3.8, -9.0, 30.2), (3.8, -19.5, 29.8))
    # 2. eyes on head (bridge of eyes at y = -3.4 -> Quake +X = +3.4)
    add_bone_empty("att_eyes",   "head",   (0.0,  0.0, 48.5), (0.0,  0.0, 55.0), (0.0,  -3.4, 51.5))

    # Hitboxes across Hitgroups 1..7:
    # 1 = head, 2 = chest, 3 = stomach, 4 = left arm, 5 = right arm, 6 = left leg, 7 = right leg
    add_bone_empty("hb_1_head",       "head",       (0.0, 0.0, 48.5), (0.0, 0.0, 55.0), (0.0, -0.3, 52.0), (3.4, 3.6, 3.8))
    add_bone_empty("hb_2_spine2",     "spine2",     (0.0, 0.0, 41.0), (0.0, 0.0, 46.0), (0.0,  0.2, 42.5), (5.4, 4.0, 4.5))
    add_bone_empty("hb_3_spine",      "spine",      (0.0, 0.0, 32.0), (0.0, 0.0, 36.5), (0.0, -0.2, 35.0), (4.6, 3.4, 3.5))
    add_bone_empty("hb_3_pelvis",     "pelvis",     (0.0, 0.0, 28.0), (0.0, 0.0, 32.0), (0.0, -0.2, 29.5), (4.8, 3.3, 3.0))
    add_bone_empty("hb_4_upperarm_l", "upperarm_l", (-6.2, 0.0, 44.5), (-6.8, -1.2, 36.0), (-6.5, -0.6, 40.2), (2.1, 2.1, 4.2))
    add_bone_empty("hb_4_forearm_l",  "forearm_l",  (-6.8, -1.2, 36.0), (-4.2, -7.2, 31.5), (-5.3, -4.5, 33.5), (1.9, 3.6, 2.5))
    add_bone_empty("hb_5_upperarm_r", "upperarm_r", ( 6.2, 0.0, 44.5), ( 6.6, -0.8, 36.0), ( 6.4, -0.4, 40.2), (2.1, 2.1, 4.2))
    add_bone_empty("hb_5_forearm_r",  "forearm_r",  ( 6.6, -0.8, 36.0), ( 4.4, -6.2, 31.0), ( 5.3, -4.0, 33.2), (1.9, 3.4, 2.5))
    add_bone_empty("hb_6_thigh_l",    "thigh_l",    (-3.3, 0.0, 28.0), (-3.5, -0.4, 15.0), (-3.4, -0.2, 21.5), (2.7, 2.7, 6.5))
    add_bone_empty("hb_6_calf_l",     "calf_l",     (-3.5, -0.4, 15.0), (-3.5, 0.4, 3.2),  (-3.5,  0.0,  9.0), (2.3, 2.4, 6.2))
    add_bone_empty("hb_7_thigh_r",    "thigh_r",    ( 3.3, 0.0, 28.0), ( 3.5, -0.4, 15.0), ( 3.4, -0.2, 21.5), (2.7, 2.7, 6.5))
    add_bone_empty("hb_7_calf_r",     "calf_r",     ( 3.5, -0.4, 15.0), ( 3.5, 0.4, 3.2),  ( 3.5,  0.0,  9.0), (2.3, 2.4, 6.2))


# ============================================================================
# 7 Sequences at 15 FPS (idle, walk, run, shoot, pain, death_back, death_fwd)
# ============================================================================

def reset_pose(arm_obj):
    for pb in arm_obj.pose.bones:
        pb.location = Vector((0.0, 0.0, 0.0))
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = Quaternion((1.0, 0.0, 0.0, 0.0))
        pb.scale = Vector((1.0, 1.0, 1.0))


def set_bone_rot_deg(pb, rx_deg=0.0, ry_deg=0.0, rz_deg=0.0):
    eul = Euler((math.radians(rx_deg), math.radians(ry_deg), math.radians(rz_deg)), "XYZ")
    pb.rotation_quaternion = eul.to_quaternion()


def keyframe_all_bones(arm_obj, frame: int):
    for pb in arm_obj.pose.bones:
        pb.keyframe_insert(data_path="location", frame=frame)
        pb.keyframe_insert(data_path="rotation_quaternion", frame=frame)


def add_pose_marker(action, frame: int, name: str):
    pm = action.pose_markers.new(name=name)
    pm.frame = frame
    return pm


def build_soldier_animations(arm_obj):
    bpy.context.scene.render.fps = 15
    if not arm_obj.animation_data:
        arm_obj.animation_data_create()
    pb = arm_obj.pose.bones

    # 1. IDLE (20 frames @ 15 fps, loop)
    act_idle = bpy.data.actions.new("idle")
    act_idle.use_fake_user = True
    act_idle["order"] = 0
    act_idle["frame_start"] = 1
    act_idle["frame_end"] = 20
    act_idle["fps"] = 15.0
    act_idle["loop"] = True
    act_idle["activity"] = "ACT_IDLE"
    arm_obj.animation_data.action = act_idle
    for f in range(1, 21):
        reset_pose(arm_obj)
        phase = 2.0 * math.pi * (f - 1) / 20.0
        breath = math.sin(phase)
        sway = math.cos(phase)
        pb["pelvis"].location = Vector((0.0, 0.0, -0.25 * breath))
        set_bone_rot_deg(pb["spine"],  2.0 * breath, 0.0, 1.5 * sway)
        set_bone_rot_deg(pb["spine2"], 3.0 * breath, 0.0, 2.0 * sway)
        set_bone_rot_deg(pb["head"],  -2.0 * breath, 0.0, -4.0 * sway)
        set_bone_rot_deg(pb["upperarm_l"], 3.5 * breath, 0.0, 0.0)
        set_bone_rot_deg(pb["upperarm_r"], 3.5 * breath, 0.0, 0.0)
        keyframe_all_bones(arm_obj, f)

    # 2. WALK (16 frames @ 15 fps, loop, footstep events at local frames 4 & 12)
    act_walk = bpy.data.actions.new("walk")
    act_walk.use_fake_user = True
    act_walk["order"] = 1
    act_walk["frame_start"] = 1
    act_walk["frame_end"] = 16
    act_walk["fps"] = 15.0
    act_walk["loop"] = True
    act_walk["activity"] = "ACT_WALK"
    arm_obj.animation_data.action = act_walk
    for f in range(1, 17):
        reset_pose(arm_obj)
        phase = 2.0 * math.pi * (f - 1) / 16.0
        s = math.sin(phase)
        c = math.cos(phase)
        pb["pelvis"].location = Vector((0.0, 0.0, 0.7 * abs(c) - 0.35))
        set_bone_rot_deg(pb["pelvis"], 3.0, 2.5 * s, 4.0 * s)
        set_bone_rot_deg(pb["spine"],  4.0, 0.0, -3.0 * s)
        set_bone_rot_deg(pb["spine2"], 4.0, 0.0, -5.0 * s)
        set_bone_rot_deg(pb["head"],  -4.0, 0.0,  4.0 * s)

        set_bone_rot_deg(pb["thigh_l"],  28.0 * s, 0.0, 0.0)
        set_bone_rot_deg(pb["calf_l"],  -32.0 * max(0.0, -s) - 6.0, 0.0, 0.0)
        set_bone_rot_deg(pb["foot_l"],   12.0 * s, 0.0, 0.0)

        set_bone_rot_deg(pb["thigh_r"], -28.0 * s, 0.0, 0.0)
        set_bone_rot_deg(pb["calf_r"],  -32.0 * max(0.0,  s) - 6.0, 0.0, 0.0)
        set_bone_rot_deg(pb["foot_r"],  -12.0 * s, 0.0, 0.0)

        set_bone_rot_deg(pb["upperarm_l"],  8.0 * s, 0.0, 0.0)
        set_bone_rot_deg(pb["upperarm_r"], -8.0 * s, 0.0, 0.0)
        keyframe_all_bones(arm_obj, f)
    add_pose_marker(act_walk, 5, "event:footstep left")
    add_pose_marker(act_walk, 13, "event:footstep right")

    # 3. RUN (12 frames @ 15 fps, loop, footstep events at local frames 3 & 9)
    act_run = bpy.data.actions.new("run")
    act_run.use_fake_user = True
    act_run["order"] = 2
    act_run["frame_start"] = 1
    act_run["frame_end"] = 12
    act_run["fps"] = 15.0
    act_run["loop"] = True
    act_run["activity"] = "ACT_RUN"
    arm_obj.animation_data.action = act_run
    for f in range(1, 13):
        reset_pose(arm_obj)
        phase = 2.0 * math.pi * (f - 1) / 12.0
        s = math.sin(phase)
        c = math.cos(phase)
        pb["pelvis"].location = Vector((0.0, 0.0, 1.6 * abs(c) - 0.9))
        set_bone_rot_deg(pb["pelvis"], 10.0, 4.0 * s, 6.0 * s)
        set_bone_rot_deg(pb["spine"],   8.0, 0.0, -5.0 * s)
        set_bone_rot_deg(pb["spine2"],  8.0, 0.0, -8.0 * s)
        set_bone_rot_deg(pb["head"],  -12.0, 0.0,  6.0 * s)

        set_bone_rot_deg(pb["thigh_l"],  46.0 * s, 0.0, 0.0)
        set_bone_rot_deg(pb["calf_l"],  -58.0 * max(0.0, -s) - 10.0, 0.0, 0.0)
        set_bone_rot_deg(pb["foot_l"],   20.0 * s, 0.0, 0.0)

        set_bone_rot_deg(pb["thigh_r"], -46.0 * s, 0.0, 0.0)
        set_bone_rot_deg(pb["calf_r"],  -58.0 * max(0.0,  s) - 10.0, 0.0, 0.0)
        set_bone_rot_deg(pb["foot_r"],  -20.0 * s, 0.0, 0.0)

        set_bone_rot_deg(pb["upperarm_l"],  16.0 * s, 0.0, 0.0)
        set_bone_rot_deg(pb["upperarm_r"], -16.0 * s, 0.0, 0.0)
        keyframe_all_bones(arm_obj, f)
    add_pose_marker(act_run, 4, "event:footstep left")
    add_pose_marker(act_run, 10, "event:footstep right")

    # 4. SHOOT (10 frames @ 15 fps, single, muzzleflash event at local frame 1)
    act_shoot = bpy.data.actions.new("shoot")
    act_shoot.use_fake_user = True
    act_shoot["order"] = 3
    act_shoot["frame_start"] = 1
    act_shoot["frame_end"] = 10
    act_shoot["fps"] = 15.0
    act_shoot["loop"] = False
    act_shoot["activity"] = "ACT_RANGE_ATTACK1"
    arm_obj.animation_data.action = act_shoot
    for f in range(1, 11):
        reset_pose(arm_obj)
        if f == 1:
            recoil = 0.35
        elif f == 2:
            recoil = 1.0
        elif f == 3:
            recoil = 0.80
        else:
            recoil = max(0.0, 1.0 - (f - 2) / 7.0) ** 1.5
        pb["pelvis"].location = Vector((0.0, 0.6 * recoil, -0.2 * recoil))
        set_bone_rot_deg(pb["spine"],  -5.0 * recoil, 0.0, -3.0 * recoil)
        set_bone_rot_deg(pb["spine2"], -9.0 * recoil, 0.0, -5.0 * recoil)
        set_bone_rot_deg(pb["head"],    4.0 * recoil, 0.0,  3.0 * recoil)
        set_bone_rot_deg(pb["upperarm_r"], -14.0 * recoil, 0.0, 0.0)
        set_bone_rot_deg(pb["forearm_r"],  -10.0 * recoil, 0.0, 0.0)
        set_bone_rot_deg(pb["upperarm_l"], -12.0 * recoil, 0.0, 0.0)
        set_bone_rot_deg(pb["forearm_l"],   -8.0 * recoil, 0.0, 0.0)
        keyframe_all_bones(arm_obj, f)
    add_pose_marker(act_shoot, 2, "event:muzzleflash")

    # 5. PAIN (10 frames @ 15 fps, single)
    act_pain = bpy.data.actions.new("pain")
    act_pain.use_fake_user = True
    act_pain["order"] = 4
    act_pain["frame_start"] = 1
    act_pain["frame_end"] = 10
    act_pain["fps"] = 15.0
    act_pain["loop"] = False
    act_pain["activity"] = "ACT_SMALL_FLINCH"
    arm_obj.animation_data.action = act_pain
    for f in range(1, 11):
        reset_pose(arm_obj)
        flinch = math.sin(math.pi * (f - 1) / 9.0)
        pb["pelvis"].location = Vector((0.5 * flinch, 1.2 * flinch, -1.5 * flinch))
        set_bone_rot_deg(pb["spine"],  -14.0 * flinch,  8.0 * flinch, 12.0 * flinch)
        set_bone_rot_deg(pb["spine2"], -18.0 * flinch, 10.0 * flinch, 16.0 * flinch)
        set_bone_rot_deg(pb["head"],   -22.0 * flinch, -8.0 * flinch, 15.0 * flinch)
        set_bone_rot_deg(pb["upperarm_l"], -25.0 * flinch, -18.0 * flinch, 0.0)
        set_bone_rot_deg(pb["upperarm_r"], -20.0 * flinch,  18.0 * flinch, 0.0)
        set_bone_rot_deg(pb["thigh_l"],  12.0 * flinch, 0.0, 0.0)
        set_bone_rot_deg(pb["calf_l"],  -20.0 * flinch, 0.0, 0.0)
        keyframe_all_bones(arm_obj, f)

    # 6. DEATH_BACK (18 frames @ 15 fps, single — falls backward onto +Y in Blender / -X in Quake)
    act_dback = bpy.data.actions.new("death_back")
    act_dback.use_fake_user = True
    act_dback["order"] = 5
    act_dback["frame_start"] = 1
    act_dback["frame_end"] = 18
    act_dback["fps"] = 15.0
    act_dback["loop"] = False
    act_dback["activity"] = "ACT_DIEBACKWARD"
    arm_obj.animation_data.action = act_dback
    for f in range(1, 19):
        reset_pose(arm_obj)
        t = min(1.0, (f - 1) / 14.0)
        ease = t * t * (3.0 - 2.0 * t)
        pb["pelvis"].location = Vector((0.0, -23.5 * ease, 14.0 * ease))
        set_bone_rot_deg(pb["pelvis"], -86.0 * ease, 0.0, 0.0)
        set_bone_rot_deg(pb["spine"],  -10.0 * math.sin(t * math.pi), 0.0, 0.0)
        set_bone_rot_deg(pb["spine2"],  12.0 * ease, 0.0, 0.0)
        set_bone_rot_deg(pb["head"],    18.0 * ease, 0.0, 12.0 * ease)
        set_bone_rot_deg(pb["upperarm_l"], -35.0 * ease, -40.0 * ease, 0.0)
        set_bone_rot_deg(pb["forearm_l"],   25.0 * ease, 0.0, 0.0)
        set_bone_rot_deg(pb["upperarm_r"], -30.0 * ease,  45.0 * ease, 0.0)
        set_bone_rot_deg(pb["forearm_r"],   20.0 * ease, 0.0, 0.0)
        set_bone_rot_deg(pb["thigh_l"],  20.0 * (1.0 - ease), -10.0 * ease, 0.0)
        set_bone_rot_deg(pb["calf_l"],  -35.0 * (1.0 - ease), 0.0, 0.0)
        set_bone_rot_deg(pb["thigh_r"],  15.0 * (1.0 - ease),  10.0 * ease, 0.0)
        set_bone_rot_deg(pb["calf_r"],  -30.0 * (1.0 - ease), 0.0, 0.0)
        keyframe_all_bones(arm_obj, f)

    # 7. DEATH_FWD (18 frames @ 15 fps, single — drops to knees then falls forward onto -Y in Blender / +X in Quake)
    act_dfwd = bpy.data.actions.new("death_fwd")
    act_dfwd.use_fake_user = True
    act_dfwd["order"] = 6
    act_dfwd["frame_start"] = 1
    act_dfwd["frame_end"] = 18
    act_dfwd["fps"] = 15.0
    act_dfwd["loop"] = False
    act_dfwd["activity"] = "ACT_DIEFORWARD"
    arm_obj.animation_data.action = act_dfwd
    for f in range(1, 19):
        reset_pose(arm_obj)
        t = min(1.0, (f - 1) / 14.0)
        ease = t * t * (3.0 - 2.0 * t)
        knee_phase = math.sin(min(1.0, t * 1.4) * math.pi)
        pb["pelvis"].location = Vector((0.0, -16.0 * ease, -24.0 * ease))
        set_bone_rot_deg(pb["pelvis"], 88.0 * ease, 0.0, 0.0)
        set_bone_rot_deg(pb["spine"],  15.0 * knee_phase, 0.0, 0.0)
        set_bone_rot_deg(pb["spine2"], 10.0 * knee_phase, 0.0, 0.0)
        set_bone_rot_deg(pb["head"],  -22.0 * ease, 0.0, -15.0 * ease)
        set_bone_rot_deg(pb["upperarm_l"], 40.0 * ease, -35.0 * ease, 0.0)
        set_bone_rot_deg(pb["upperarm_r"], 35.0 * ease,  35.0 * ease, 0.0)
        set_bone_rot_deg(pb["thigh_l"],  35.0 * knee_phase, 0.0, 0.0)
        set_bone_rot_deg(pb["calf_l"],  -65.0 * knee_phase, 0.0, 0.0)
        set_bone_rot_deg(pb["thigh_r"],  30.0 * knee_phase, 0.0, 0.0)
        set_bone_rot_deg(pb["calf_r"],  -60.0 * knee_phase, 0.0, 0.0)
        keyframe_all_bones(arm_obj, f)

    arm_obj.animation_data.action = act_idle


# ============================================================================
# Preview Rendering (7 Sequence Frames + Ragdoll Capsule Overlay Render)
# ============================================================================

def setup_render_studio():
    scene = bpy.context.scene
    avail_engines = [
        e.identifier for e in scene.render.bl_rna.properties["engine"].enum_items
    ]
    if "BLENDER_EEVEE_NEXT" in avail_engines:
        scene.render.engine = "BLENDER_EEVEE_NEXT"
    elif "BLENDER_EEVEE" in avail_engines:
        scene.render.engine = "BLENDER_EEVEE"
    else:
        scene.render.engine = "BLENDER_WORKBENCH"

    scene.render.resolution_x = 420
    scene.render.resolution_y = 480
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = False

    world = bpy.data.worlds.new("SoldierWorld")
    scene.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs[0].default_value = (0.14, 0.16, 0.19, 1.0)
        bg.inputs[1].default_value = 1.1

    # Key + Fill + Rim lights
    for name, energy, rot_deg in (
        ("KeyLight",  3.5, (52.0, 0.0,  32.0)),
        ("FillLight", 1.8, (62.0, 0.0, -48.0)),
        ("RimLight",  2.2, (120.0, 0.0, 160.0)),
    ):
        ldata = bpy.data.lights.new(name, type="SUN")
        ldata.energy = energy
        lobj = bpy.data.objects.new(name, ldata)
        bpy.context.collection.objects.link(lobj)
        lobj.rotation_euler = Euler(tuple(math.radians(a) for a in rot_deg), "XYZ")

    cam_data = bpy.data.cameras.new("PreviewCam")
    cam_data.lens = 45.0
    cam_obj = bpy.data.objects.new("PreviewCam", cam_data)
    bpy.context.collection.objects.link(cam_obj)
    scene.camera = cam_obj
    return cam_obj


def aim_camera(cam_obj, loc, target):
    cam_obj.location = Vector(loc)
    direction = Vector(target) - Vector(loc)
    cam_obj.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()


def build_ragdoll_overlay_meshes(arm_obj):
    """
    Creates glowing wireframe 3D capsule & box meshes in Blender
    matching the 15 ragdoll definitions on `arm_obj` so they can be rendered directly
    over the soldier mesh.
    """
    overlay_objs = []

    mat_wire = bpy.data.materials.new("RagdollCapsuleWire")
    mat_wire.use_nodes = True
    bsdf_w = mat_wire.node_tree.nodes.get("Principled BSDF")
    if bsdf_w:
        bsdf_w.inputs["Base Color"].default_value = (0.20, 1.0, 0.55, 1.0)
        if "Emission Color" in bsdf_w.inputs:
            bsdf_w.inputs["Emission Color"].default_value = (0.20, 1.0, 0.55, 1.0)
        if "Emission Strength" in bsdf_w.inputs:
            bsdf_w.inputs["Emission Strength"].default_value = 2.0

    for bone in arm_obj.data.bones:
        if "zr_shape" not in bone:
            continue
        shape = str(bone["zr_shape"])
        r = float(bone["zr_radius"])
        L = float(bone["zr_length"])
        # Slight visual clearance so wireframe cages wrap cleanly around opaque armor plates
        r_vis = r + (0.85 if bone.name in ("pelvis", "spine2") else 0.25)

        head = bone.head_local.copy()
        tail = bone.tail_local.copy()
        b_dir = (tail - head)
        if b_dir.length < 1e-4:
            b_dir = Vector((0.0, 0.0, 1.0))
        else:
            b_dir.normalize()

        bm = bmesh.new()
        uv_l = bm.loops.layers.uv.new("UVMap")

        if shape == "box":
            p0 = head
            p1 = head + b_dir * L
            rings = [
                oriented_ring(p0, b_dir, r_vis, r_vis, 4),
                oriented_ring(p1, b_dir, r_vis, r_vis, 4),
            ]
        else:
            rings = []
            for deg in (-75, -40, 0):
                rad = math.radians(deg)
                z_off = r * math.sin(rad)
                rr = r_vis * math.cos(rad)
                rings.append(oriented_ring(head + b_dir * (r + z_off), b_dir, rr, rr, 10))
            for deg in (0, 40, 75):
                rad = math.radians(deg)
                z_off = r * math.sin(rad)
                rr = r_vis * math.cos(rad)
                rings.append(oriented_ring(head + b_dir * (r + L + z_off), b_dir, rr, rr, 10))

        add_lofted_tube(bm, uv_l, rings, [{} for _ in rings], 0, 0, cap_start=True, cap_end=True)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)

        m_wire = bpy.data.meshes.new(f"ragdoll_wire_{bone.name}")
        bm.to_mesh(m_wire)
        bm.free()

        obj_w = bpy.data.objects.new(f"ragdoll_wire_{bone.name}", m_wire)
        bpy.context.collection.objects.link(obj_w)
        obj_w.data.materials.append(mat_wire)
        wf = obj_w.modifiers.new(name="Wire", type="WIREFRAME")
        wf.thickness = 0.26
        wf.use_replace = True
        overlay_objs.append(obj_w)

    return overlay_objs


# Complete 5x7 Bitmap Font for Labeling Preview Contact Sheets
FONT_5X7 = {
    "A": ["01110","10001","10001","11111","10001","10001","10001"],
    "B": ["11110","10001","10001","11110","10001","10001","11110"],
    "C": ["01111","10000","10000","10000","10000","10000","01111"],
    "D": ["11110","10001","10001","10001","10001","10001","11110"],
    "E": ["11111","10000","10000","11110","10000","10000","11111"],
    "F": ["11111","10000","10000","11110","10000","10000","10000"],
    "G": ["01111","10000","10000","10111","10001","10001","01110"],
    "H": ["10001","10001","10001","11111","10001","10001","10001"],
    "I": ["11111","00100","00100","00100","00100","00100","11111"],
    "J": ["00111","00010","00010","00010","10010","10010","01100"],
    "K": ["10001","10010","10100","11000","10100","10010","10001"],
    "L": ["10000","10000","10000","10000","10000","10000","11111"],
    "M": ["10001","11011","10101","10101","10001","10001","10001"],
    "N": ["10001","11001","10101","10011","10001","10001","10001"],
    "O": ["01110","10001","10001","10001","10001","10001","01110"],
    "P": ["11110","10001","10001","11110","10000","10000","10000"],
    "Q": ["01110","10001","10001","10001","10101","10010","01101"],
    "R": ["11110","10001","10001","11110","10100","10010","10001"],
    "S": ["01111","10000","10000","01110","00001","00001","11110"],
    "T": ["11111","00100","00100","00100","00100","00100","00100"],
    "U": ["10001","10001","10001","10001","10001","10001","01110"],
    "V": ["10001","10001","10001","10001","10001","01010","00100"],
    "W": ["10001","10001","10001","10101","10101","11011","10001"],
    "X": ["10001","10001","01010","00100","01010","10001","10001"],
    "Y": ["10001","10001","01010","00100","00100","00100","00100"],
    "Z": ["11111","00001","00010","00100","01000","10000","11111"],
    "0": ["01110","10001","10011","10101","11001","10001","01110"],
    "1": ["00100","01100","00100","00100","00100","00100","01110"],
    "2": ["01110","10001","00001","00110","01000","10000","11111"],
    "3": ["11110","00001","00001","01110","00001","00001","11110"],
    "4": ["10010","10010","10010","11111","00010","00010","00010"],
    "5": ["11111","10000","11110","00001","00001","10001","01110"],
    "6": ["01110","10000","10000","11110","10001","10001","01110"],
    "7": ["11111","00001","00010","00100","01000","01000","01000"],
    "8": ["01110","10001","10001","01110","10001","10001","01110"],
    "9": ["01110","10001","10001","01111","00001","00001","01110"],
    "(": ["00010","00100","01000","01000","01000","00100","00010"],
    ")": ["01000","00100","00010","00010","00010","00100","01000"],
    "-": ["00000","00000","00000","11111","00000","00000","00000"],
    "/": ["00001","00010","00100","00100","01000","10000","00000"],
    "_": ["00000","00000","00000","00000","00000","00000","11111"],
    ":": ["00000","00100","00100","00000","00100","00100","00000"],
    " ": ["00000","00000","00000","00000","00000","00000","00000"],
}


def draw_label_on_rgba(buf: bytearray, width: int, height: int, x0: int, y0: int, text: str, scale: int = 2, color=(245, 240, 210)):
    cx = x0
    for ch in text.upper():
        glyph = FONT_5X7.get(ch, FONT_5X7[" "])
        for gy in range(7):
            for gx in range(5):
                if glyph[gy][gx] == "1":
                    for sy in range(scale):
                        for sx in range(scale):
                            px = cx + gx * scale + sx
                            py = y0 + gy * scale + sy
                            if 0 <= px < width and 0 <= py < height:
                                idx = (py * width + px) * 4
                                buf[idx + 0] = color[0]
                                buf[idx + 1] = color[1]
                                buf[idx + 2] = color[2]
                                buf[idx + 3] = 255
        cx += 6 * scale


def load_blender_png_topdown(filepath: str):
    img = bpy.data.images.load(filepath)
    w, h = img.size
    floats = list(img.pixels)
    bpy.data.images.remove(img)
    out = bytearray(w * h * 4)
    # Flip Blender bottom-up pixels to top-down PNG buffer
    for y in range(h):
        src_y = h - 1 - y
        for x in range(w):
            s_idx = (src_y * w + x) * 4
            d_idx = (y * w + x) * 4
            out[d_idx + 0] = min(255, max(0, int(floats[s_idx + 0] * 255.0 + 0.5)))
            out[d_idx + 1] = min(255, max(0, int(floats[s_idx + 1] * 255.0 + 0.5)))
            out[d_idx + 2] = min(255, max(0, int(floats[s_idx + 2] * 255.0 + 0.5)))
            out[d_idx + 3] = 255
    return w, h, out


def render_previews(arm_obj, meshes):
    body_obj, bare_obj, helm_obj = meshes
    cam_obj = setup_render_studio()
    scene = bpy.context.scene

    # 1. Render 8 panels (7 sequences + bare head bodygroup)
    panels = [
        ("idle",       5,  True,  "IDLE (F5) - HELMET"),
        ("walk",       4,  True,  "WALK (F4) - STEP L"),
        ("run",        3,  True,  "RUN (F3) - STEP L"),
        ("shoot",      2,  True,  "SHOOT (F2) - MUZZLE"),
        ("pain",       5,  True,  "PAIN (F5) - FLINCH"),
        ("death_back", 15, True,  "DEATH_BACK (F15)"),
        ("death_fwd",  15, True,  "DEATH_FWD (F15)"),
        ("idle",       1,  False, "BODYGROUP 0: BARE HEAD"),
    ]

    panel_images = []
    for idx, (seq_name, frame_no, use_helmet, label) in enumerate(panels):
        bare_obj.hide_render = use_helmet
        helm_obj.hide_render = not use_helmet

        arm_obj.animation_data.action = bpy.data.actions[seq_name]
        scene.frame_set(frame_no)

        if seq_name in ("death_back", "death_fwd"):
            aim_camera(cam_obj, (-62.0, -58.0, 38.0), (0.0, 0.0, 14.0))
        elif not use_helmet:
            aim_camera(cam_obj, (-28.0, -45.0, 50.0), (0.0, 0.0, 46.0))
        else:
            aim_camera(cam_obj, (-48.0, -68.0, 36.0), (0.0, -2.0, 28.0))

        indiv_path = os.path.join(OUT_DIR, f"preview_{idx+1}_{seq_name}.png")
        scene.render.filepath = indiv_path
        bpy.ops.render.render(write_still=True)
        pw, ph, pbuf = load_blender_png_topdown(indiv_path)
        draw_label_on_rgba(pbuf, pw, ph, 14, 14, label, scale=2)
        panel_images.append((pw, ph, pbuf))

    # Stitch 4x2 contact sheet: out/soldier_sequences_preview.png
    pw, ph, _ = panel_images[0]
    sheet_w = pw * 4
    sheet_h = ph * 2
    sheet_buf = bytearray(sheet_w * sheet_h * 4)
    for idx, (_, _, pbuf) in enumerate(panel_images):
        col = idx % 4
        row = idx // 4
        for y in range(ph):
            dst_y = row * ph + y
            dst_start = (dst_y * sheet_w + col * pw) * 4
            src_start = y * pw * 4
            sheet_buf[dst_start:dst_start + pw * 4] = pbuf[src_start:src_start + pw * 4]

    seq_sheet_path = os.path.join(OUT_DIR, "soldier_sequences_preview.png")
    write_png_rgba(seq_sheet_path, sheet_w, sheet_h, bytes(sheet_buf))

    # 2. Render Ragdoll Capsules Overlaid on Mesh (Front-3/4 + Side Views)
    bare_obj.hide_render = True
    helm_obj.hide_render = False
    arm_obj.animation_data.action = bpy.data.actions["idle"]
    reset_pose(arm_obj)
    scene.frame_set(1)

    overlay_objs = build_ragdoll_overlay_meshes(arm_obj)

    rag_views = [
        ((-42.0, -76.0, 34.0), (0.0, 0.0, 28.0), "RAGDOLL 15 CAPSULES - FRONT 3 4"),
        ((-82.0,   0.0, 32.0), (0.0, -2.0, 28.0), "RAGDOLL 15 CAPSULES - SIDE VIEW"),
    ]
    rag_panels = []
    for v_idx, (cam_loc, cam_tgt, v_label) in enumerate(rag_views):
        aim_camera(cam_obj, cam_loc, cam_tgt)
        tmp_path = os.path.join(OUT_DIR, f"ragdoll_view_{v_idx}.png")
        scene.render.filepath = tmp_path
        bpy.ops.render.render(write_still=True)
        rw, rh, rbuf = load_blender_png_topdown(tmp_path)
        draw_label_on_rgba(rbuf, rw, rh, 14, 14, v_label, scale=2, color=(255, 225, 80))
        rag_panels.append((rw, rh, rbuf))
        if os.path.exists(tmp_path):
            os.remove(tmp_path)

    rw, rh, _ = rag_panels[0]
    rag_w = rw * 2
    rag_h = rh
    rag_buf = bytearray(rag_w * rag_h * 4)
    for v_idx, (_, _, rbuf) in enumerate(rag_panels):
        for y in range(rh):
            dst_start = (y * rag_w + v_idx * rw) * 4
            src_start = y * rw * 4
            rag_buf[dst_start:dst_start + rw * 4] = rbuf[src_start:src_start + rw * 4]

    rag_preview_path = os.path.join(OUT_DIR, "soldier_ragdoll_preview.png")
    write_png_rgba(rag_preview_path, rag_w, rag_h, bytes(rag_buf))

    for o in overlay_objs:
        bpy.data.objects.remove(o, do_unlink=True)

    return seq_sheet_path, rag_preview_path


# ============================================================================
# Main Entrypoint
# ============================================================================

def main():
    os.makedirs(MODELS_DIR, exist_ok=True)
    clear_scene()

    tex_path = os.path.join(MODELS_DIR, "soldier.png")
    generate_soldier_texture(tex_path, width=256, height=128)
    print(f"[Soldier] Generated 256x128 Quake-palette texture: {tex_path}")

    arm_obj = create_soldier_armature()
    meshes, _ = build_soldier_meshes(arm_obj, tex_path)
    add_attachments_and_hitboxes(arm_obj)
    build_soldier_animations(arm_obj)

    iqm_path = os.path.join(MODELS_DIR, "soldier.iqm")
    zsk_path = os.path.join(MODELS_DIR, "soldier.zsk")

    # Ensure all 3 meshes are visible and active for export
    for m in meshes:
        m.hide_render = False
        m.hide_viewport = False

    zero_export_skel.export_zero_skeletal_model(
        bpy.context,
        out_iqm_path=iqm_path,
        scale_factor=1.0,
        write_zsk=True,
        write_skin=False,
        forward_axis="-Y",
    )
    print(f"[Soldier] Exported IQM + ZSK (-Y -> Quake +X): {iqm_path}")

    # Validate immediately with iqm_check
    report = iqm_check.validate_iqm_and_zsk(iqm_path, zsk_path)
    if not report["ok"]:
        raise RuntimeError(f"IQM/ZSK validation failed: {report['errors']}")
    st = report["stats"]
    print(
        f"[Soldier] Validated IQM ({st['num_triangles']} tris, {st['num_joints']} joints) "
        f"& ZSK ({len(st['zsk']['ragdolls'])} ragdoll parts, {len(st['zsk']['events'])} events)"
    )

    # Render sequence previews and ragdoll overlay preview
    seq_sheet, rag_sheet = render_previews(arm_obj, meshes)
    print(f"[Soldier] Rendered sequence sheet: {seq_sheet}")
    print(f"[Soldier] Rendered ragdoll overlay: {rag_sheet}")


if __name__ == "__main__":
    main()
